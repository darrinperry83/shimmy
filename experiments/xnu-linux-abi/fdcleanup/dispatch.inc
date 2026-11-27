int rd_linux_close_range(proc_t,uint32_t,uint32_t,uint32_t);
int rd_linux_sync(void);
static int64_t rd_linux_fdcleanup(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    int error=nr==81?rd_linux_sync():rd_linux_close_range(p,
        (uint32_t)get_saved_state_reg(state,0),(uint32_t)get_saved_state_reg(state,1),
        (uint32_t)get_saved_state_reg(state,2));
    return error?-rd_linux_errno(error):0;
}
