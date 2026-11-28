/* Linux's versioned wire layout and the supported set-ID transition. */
struct rd_linux_cap_word {
 uint32_t effective,permitted,inheritable;
};
_Static_assert(sizeof(struct rd_linux_cap_word)==12,"Linux capability ABI");
pid_t rd_linux_pid_public(struct proc *,pid_t);
proc_t rd_linux_pid_resolve(struct proc *,pid_t);
int rd_linux_cap_keep(proc_t,bool);
int rd_linux_cap_restrict(proc_t,unsigned,unsigned);
int rd_linux_cap_drop_bound(proc_t,unsigned);
void rd_linux_cap_on_exec(proc_t);
unsigned rd_linux_cap_native_set(kauth_cred_t);
bool rd_linux_cap_authorize(kauth_cred_t,unsigned);

static bool rd_linux_cap_root_identity(kauth_cred_t cred)
{
 return kauth_cred_getuid(cred)==0||kauth_cred_getruid(cred)==0||kauth_cred_getsvuid(cred)==0;
}

/* Restricted workers use native POSIX IDs, ACLs, and explicit capabilities. */
static bool rd_linux_bounded_allowed(uint64_t nr,uint64_t first,uint64_t second,bool can_chown)
{
 switch(nr){
 case 17: case 19: case 20: case 21: case 22: case 23: case 24: case 25:
 case 26: case 27: case 28: case 32: case 34: case 35: case 36: case 37: case 38:
 case 43: case 44: case 45: case 46: case 48: case 49: case 50: case 52: case 53:
 case 56: case 57: case 59: case 61: case 62: case 63: case 64: case 65: case 66:
 case 67: case 68: case 69: case 70: case 72: case 73: case 74: case 78:
 case 79: case 80: case 81: case 82: case 83: case 85: case 86: case 87: case 89:
 case 90: case 91: case 93: case 94: case 95: case 96: case 98: case 99:
 case 101: case 113: case 114: case 115: case 124:
 case 132: case 133: case 134: case 135: case 139:
 case 143: case 144: case 145: case 146: case 147: case 148: case 149: case 150:
 case 155: case 156: case 157: case 158: case 159: case 160:
 case 169: case 172: case 173: case 174: case 175: case 176: case 177: case 178: case 179:
 case 198: case 199: case 200: case 201: case 202: case 203: case 204: case 205:
 case 206: case 207: case 208: case 209: case 210: case 211: case 212:
 case 214: case 215: case 220: case 221: case 222: case 226: case 233:
 case 242: case 260: case 269: case 276: case 278: case 279: case 281:
 case 291: case 292: case 293: case 424: case 434: case 435: case 436: case 441: case 452:
  return true;
 case 54: case 55:
  return can_chown;
 case 29:
  return second==0x5411||second==0x541b; /* socket queue queries */
 case 167:
  return first==1||first==2||(first>=7&&first<=8)||first==15||first==16||
      (first>=23&&first<=24)||(first>=27&&first<=28)||(first>=38&&first<=39)||
      first==47||first==65||first==66;
 default:
  return false;
 }
}

/* Authorization for the temporary, still-UID-0 set-ID credential. This
 * precedes every Linux syscall, including paths that delegate to native root
 * checks. Linux ELFs reach it before any Darwin or Mach trap interpretation. */
static bool rd_linux_cap_dispatch_allowed(uint64_t nr,uint64_t first,uint64_t second)
{
 kauth_cred_t cred=kauth_cred_get();
 unsigned flags=posix_cred_get(cred)->cr_flags;
 if(!(flags&CRF_RDXNU_ID_RESTRICTED)||!rd_linux_cap_root_identity(cred))
  return !(flags&CRF_RDXNU_NO_ROOT_OVERRIDE)||
      rd_linux_bounded_allowed(nr,first,second,rd_linux_cap_authorize(cred,1U));
 switch(nr){
 case 90: case 91: case 93: case 94:
 case 143: case 144: case 145: case 146: case 147: case 148: case 149: case 150:
 case 158: case 159:
 case 172: case 173: case 174: case 175: case 176: case 177: case 178:
  return true;
 case 167:
  return first==7||first==8||first==23||first==24||first==27||first==47;
 default:
  return false;
 }
}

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
 bool root=kauth_cred_getuid(cred)==0;
 bool root_identity=rd_linux_cap_root_identity(cred);
 unsigned flags=posix_cred_get(cred)->cr_flags;
 unsigned native_set=rd_linux_cap_native_set(cred);
 kauth_cred_unref(&cred);
 if(!self)proc_rele(target);
 struct rd_linux_cap_word current[2]={};
 if(flags&CRF_RDXNU_ID_RESTRICTED){
  current[0].effective=(flags&CRF_RDXNU_CAP_EFFECTIVE)>>4;
  current[0].permitted=(flags&CRF_RDXNU_CAP_PERMITTED)>>6;
 }else if(root_identity){
  current[0].permitted=native_set;
  current[0].effective=root?current[0].permitted:0;
 }
 if(!setting)return copyout(current,data,size)?-14:0;
 if(!memcmp(words,current,size))return 0;
 uint32_t requested=words[0].effective|words[0].permitted|words[0].inheritable;
 uint32_t high=(words[1].effective|words[1].permitted|words[1].inheritable)&0x1ffU;
 if((flags&CRF_RDXNU_NO_ROOT_OVERRIDE)&&
    ((requested&~current[0].permitted)||high))return -1;
 if(words[0].inheritable||high||(requested&~0xc0U))return root_identity?-95:-1;
 if(!requested&&!root_identity&&!(flags&CRF_RDXNU_ID_RESTRICTED))return 0;
 int error=rd_linux_cap_restrict(p,words[0].effective,words[0].permitted);
 return error?-rd_linux_errno(error):0;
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
static int64_t rd_linux_cap_prctl(proc_t p,arm_saved_state_t *state)
{
 uint64_t option=get_saved_state_reg(state,0),value=get_saved_state_reg(state,1);
 kauth_cred_t cred=kauth_cred_get();
 unsigned flags=posix_cred_get(cred)->cr_flags;
 if(option==7)return (flags&CRF_RDXNU_KEEP_CAPS)!=0;
 if(option==27)return (flags&CRF_RDXNU_KEEP_CAPS)?16:0;
 if(option==23){
  if(value>40)return -22;
  unsigned bound=RDXNU_CAP_NATIVE_SET&~((flags&CRF_RDXNU_BOUND_DENY)>>16);
  return (bound&(1ULL<<value))!=0;
 }
 if(option==24){
  if(value>40)return -22;
  int error=rd_linux_cap_drop_bound(p,(unsigned)value);
  return error?-rd_linux_errno(error):0;
 }
 if(option==8){
  if(value>1)return -22;
  int error=rd_linux_cap_keep(p,value!=0);
  return error?-rd_linux_errno(error):0;
 }
 if(!rd_linux_cap_authorize(cred,0x100U))return -1;
 return value?-95:rd_linux_cap_keep(p,false);
}
