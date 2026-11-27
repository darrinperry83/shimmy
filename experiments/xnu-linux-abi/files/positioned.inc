/* Native held-descriptor I/O preserves offsets, faults, permissions and seals. */
static int64_t rd_linux_positioned(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    int fd=(int)get_saved_state_reg(state,0);user_addr_t buffer=get_saved_state_reg(state,1);
    user_size_t count=get_saved_state_reg(state,2);off_t offset=(off_t)get_saved_state_reg(state,3);
    if(count>INT64_MAX||offset<0)return -22;
    user_ssize_t amount=0;int error;
    if(nr==67){struct pread_nocancel_args args={.fd=fd,.buf=buffer,.nbyte=count,.offset=offset};error=pread_nocancel(p,&args,&amount);}
    else{struct pwrite_nocancel_args args={.fd=fd,.buf=buffer,.nbyte=count,.offset=offset};error=pwrite_nocancel(p,&args,&amount);}
    return error?-rd_linux_errno(error):amount;
}
