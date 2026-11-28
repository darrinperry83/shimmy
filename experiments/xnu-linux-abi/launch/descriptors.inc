/* Included in kern_descrip.c; publication is bounded to single-thread procs.
 * Linux thread creation remains unsupported, but check rather than assume it. */
#include <sys/user.h>
static bool rd_launch_single_thread(struct proc *p)
{
    unsigned count=0;struct uthread *uth;proc_lock(p);
    TAILQ_FOREACH(uth,&p->p_uthlist,uu_list)count++;
    proc_unlock(p);return count==1;
}
int rd_linux_dup3(struct proc *p,int from,int to,uint32_t flags,int32_t *result)
{
    if(from==to||(flags&~0x80000U))return EINVAL;
    if(!rd_launch_single_thread(p))return ENOTSUP;
    if(rd_linux_epoll_close_alias(p,to))return ENOTSUP;
    struct dup2_args args={.from=from,.to=to};int error=sys_dup2(p,&args,result);
    if(!error&&(flags&0x80000)){struct fcntl_args cmd={.fd=to,.cmd=F_SETFD,.arg=FD_CLOEXEC};
        int32_t ignored;error=sys_fcntl(p,&cmd,&ignored);}
    return error;
}
