int rd_linux_memfd_create(struct proc *,user_addr_t,uint32_t,int32_t *);
int rd_linux_memfd_seals(struct proc *,int,int,uint32_t,int32_t *);
static int64_t rd_linux_memfd_dispatch(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    int32_t result=0;int error;
    if(nr==279)error=rd_linux_memfd_create(p,get_saved_state_reg(state,0),(uint32_t)get_saved_state_reg(state,1),&result);
    else error=rd_linux_memfd_seals(p,(int)get_saved_state_reg(state,0),(int)get_saved_state_reg(state,1),(uint32_t)get_saved_state_reg(state,2),&result);
    return error?-rd_linux_errno(error):result;
}
