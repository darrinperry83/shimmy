int rd_linux_groups(proc_t,bool,int,user_addr_t,int32_t *);
static int64_t rd_linux_service_setup(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    int32_t result=0;int error=rd_linux_groups(p,nr==159,
        (int)get_saved_state_reg(state,0),get_saved_state_reg(state,1),&result);
    return error?-rd_linux_errno(error):result;
}
