/* Linux's versioned wire layout. A task whose real, effective and saved UIDs
 * are all nonzero has no Linux capabilities in this credential backend. */
struct rd_linux_cap_word {
 uint32_t effective,permitted,inheritable;
};
_Static_assert(sizeof(struct rd_linux_cap_word)==12,"Linux capability ABI");
pid_t rd_linux_pid_public(struct proc *,pid_t);
proc_t rd_linux_pid_resolve(struct proc *,pid_t);

static int64_t rd_linux_caps(proc_t p,arm_saved_state_t *state,bool setting)
{
 const uint32_t preferred=0x20080522;
 user_addr_t header=get_saved_state_reg(state,0),data=get_saved_state_reg(state,1);
 uint32_t version;
 if(copyin(header,&version,sizeof(version)))return -14;
 unsigned count;
 switch(version){
 case 0x19980330: count=1;break;
 case 0x20071026:
 case 0x20080522: count=2;break;
 default:
  if(copyout(&preferred,header,sizeof(preferred)))return -14;
  return !setting&&!data?0:-22;
 }
 if(!setting&&!data)return 0;

 pid_t pid;
 if(copyin(header+sizeof(version),&pid,sizeof(pid)))return -14;
 bool self=pid==0||pid==rd_linux_pid_public(p,proc_getpid(p));
 if(setting&&!self)return -1;
 if(pid<0)return -22;
 struct rd_linux_cap_word words[2]={};
 size_t size=count*sizeof(words[0]);
 if(setting&&copyin(data,words,size))return -14;
 proc_t target=self?p:rd_linux_pid_resolve(p,pid);
 if(target==PROC_NULL)return -3;
 if(!self&&!(os_atomic_load(&target->p_ladvflag,acquire)&P_RDXNU_LINUX)){
  proc_rele(target);
  return -3;
 }
 kauth_cred_t cred=kauth_cred_proc_ref(target);
 bool root_identity=kauth_cred_getuid(cred)==0||kauth_cred_getruid(cred)==0||
    kauth_cred_getsvuid(cred)==0;
 kauth_cred_unref(&cred);
 if(!self)proc_rele(target);
 if(root_identity)return -95;
 if(!setting)return copyout(words,data,size)?-14:0;

 /* An empty update to an empty set is idempotent. An empty permitted set
  * cannot supply effective or inheritable authority. Ignore bits above 40. */
 uint32_t low=words[0].effective|words[0].permitted|words[0].inheritable;
 uint32_t high=words[1].effective|words[1].permitted|words[1].inheritable;
 return low||(high&0x1ffU)?-1:0;
}

/* This personality has no grantable ambient/inheritable capability state.
 * Report absence accurately; never acknowledge privilege grants or drops in
 * the separate effective/permitted/bounding capability APIs. */
static int64_t rd_linux_empty_ambient(arm_saved_state_t *state)
{
 uint64_t operation=get_saved_state_reg(state,1),capability=get_saved_state_reg(state,2);
 uint64_t extra=get_saved_state_reg(state,3)|get_saved_state_reg(state,4);
 if(operation==4)return (capability|extra)?-22:0;
 if(capability>40||extra)return -22;
 if(operation==1||operation==3)return 0;
 if(operation==2)return -1; /* No inheritable capability can authorize a raise. */
 return -22;
}
/* The only supported securebits/keepcaps policy is the native default:
 * root-based authorization and no privilege retention after an irreversible
 * uid drop. Refuse policy changes until every corresponding check exists. */
static int64_t rd_linux_default_securebits(proc_t p,arm_saved_state_t *state)
{
 uint64_t option=get_saved_state_reg(state,0),value=get_saved_state_reg(state,1);
 if(option==7||option==27)return 0;
 if(option==8)return value>1?-22:(value?-95:0);
 kauth_cred_t cred=kauth_cred_proc_ref(p);bool root=kauth_cred_getuid(cred)==0;kauth_cred_unref(&cred);
 if(!root)return -1;
 return value?-95:0;
}
