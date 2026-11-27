int rd_linux_pidfd_open(proc_t,pid_t,uint32_t,int32_t *);
int rd_linux_pidfd_signal(proc_t,int,unsigned,user_addr_t,uint32_t);
int rd_linux_pidfd_wait(proc_t,int,user_addr_t,uint32_t,user_addr_t);
static int64_t rd_linux_pidfd_dispatch(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    uint64_t a0=get_saved_state_reg(state,0),a1=get_saved_state_reg(state,1),a2=get_saved_state_reg(state,2),a3=get_saved_state_reg(state,3);
    int error=0;int32_t result=0;
    if(nr==434)error=rd_linux_pidfd_open(p,(pid_t)a0,(uint32_t)a1,&result);
    else if(nr==424)error=rd_linux_pidfd_signal(p,(int)a0,(unsigned)a1,a2,(uint32_t)a3);
    else error=rd_linux_pidfd_wait(p,(int)a1,a2,(uint32_t)a3,get_saved_state_reg(state,4));
    return error?-rd_linux_errno(error):result;
}
