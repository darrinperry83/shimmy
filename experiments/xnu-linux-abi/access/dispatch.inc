int rd_linux_access(struct proc *,int,user_addr_t,uint32_t,uint32_t);
static int64_t rd_linux_access_dispatch(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    int fd=(int)get_saved_state_reg(state,0);if(fd==-100)fd=AT_FDCWD;
    uint32_t flags=nr==439?(uint32_t)get_saved_state_reg(state,3):0;
    int error=rd_linux_access(p,fd,get_saved_state_reg(state,1),(uint32_t)get_saved_state_reg(state,2),flags);
    return error?-rd_linux_errno(error):0;
}
