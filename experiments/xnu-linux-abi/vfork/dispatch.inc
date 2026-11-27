/* Explicit VM experiment switch; ordinary fork and native tasks retain their
 * existing path. Other CLONE_VM combinations remain unsupported. */
static int rd_linux_vfork_enabled;
extern uint64_t rd_linux_vfork_live;
void *rd_linux_vfork_begin(task_t);
void rd_linux_vfork_end(void *,bool);
bool rd_linux_vfork_borrowed(task_t);
SYSCTL_INT(_kern,OID_AUTO,rdxnu_linux_vfork,CTLFLAG_RW,&rd_linux_vfork_enabled,0,"Enable experimental Linux shared-map vfork");
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_linux_vfork_live,CTLFLAG_RD,&rd_linux_vfork_live,"Live shared-map vfork lifecycle records");
static bool rd_linux_vfork_flags(uint64_t flags,uint64_t stack,uint64_t tls)
{return flags==0x4111&&stack&&!(stack&15)&&!tls;}
static int rd_linux_clone(struct proc *p,arm_saved_state_t *state,int32_t *result)
{
    uint64_t flags=get_saved_state_reg(state,0);
    void *token=NULL;
    if(flags&0x100){
        if(!os_atomic_load(&rd_linux_vfork_enabled,relaxed))return ENOTSUP;
        token=rd_linux_vfork_begin(proc_task(p));if(!token)return ENOTSUP;
    }
    struct fork_args args={};int error=fork(p,&args,result);
    if(token)rd_linux_vfork_end(token,error!=0);
    return error;
}
