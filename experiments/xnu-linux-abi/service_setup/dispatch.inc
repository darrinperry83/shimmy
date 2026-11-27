int rd_linux_groups(proc_t,bool,int,user_addr_t,int32_t *);
/* Native credentials, including saved IDs, MAC authorization, task security
 * tokens and set-id taint. Never report a uid drop while retaining root. */
static int64_t rd_linux_identity(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    uint32_t identity=(uint32_t)get_saved_state_reg(state,0);int32_t result=0;int error;
    if(identity==UINT32_MAX)return -22;
    if(nr==146){struct setuid_args args={.uid=identity};error=setuid(p,&args,&result);}
    else{struct setgid_args args={.gid=identity};error=setgid(p,&args,&result);}
    return error?-rd_linux_errno(error):0;
}
static int64_t rd_linux_service_setup(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    int32_t result=0;int error=rd_linux_groups(p,nr==159,
        (int)get_saved_state_reg(state,0),get_saved_state_reg(state,1),&result);
    return error?-rd_linux_errno(error):result;
}
