int rd_linux_inotify_create(struct proc *,uint32_t,int32_t *);
int rd_linux_inotify_watch(struct proc *,int,user_addr_t,uint32_t,int32_t *);
int rd_linux_inotify_remove(struct proc *,int,int);
bool rd_linux_inotify_getfl(struct proc *,int,int64_t *);
static int64_t rd_linux_inotify_dispatch(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    uint64_t a0=get_saved_state_reg(state,0),a1=get_saved_state_reg(state,1),a2=get_saved_state_reg(state,2);
    int32_t result=0;int error;
    if(nr==26)error=rd_linux_inotify_create(p,(uint32_t)a0,&result);
    else if(nr==27)error=rd_linux_inotify_watch(p,(int)a0,a1,(uint32_t)a2,&result);
    else error=rd_linux_inotify_remove(p,(int)a0,(int)a1);
    return error?-rd_linux_errno(error):result;
}
