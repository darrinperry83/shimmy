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

/* The 64-bit ARM syscall carries the full offset in x3. A v2 offset of -1
 * uses the descriptor position. Keep vector import and I/O in XNU. */
static int64_t rd_linux_vector_io(proc_t p, arm_saved_state_t *state, uint64_t nr)
{
    int fd = (int)get_saved_state_reg(state, 0);
    user_addr_t iov = get_saved_state_reg(state, 1);
    uint64_t count = get_saved_state_reg(state, 2);
    bool v2 = nr == 286 || nr == 287;
    bool positioned = nr != 65 && nr != 66;
    bool reading = nr == 65 || nr == 69 || nr == 286;
    off_t offset = positioned ? (off_t)get_saved_state_reg(state, 3) : 0;

    if (count > UIO_MAXIOV || offset < (v2 ? -1 : 0)) return -22;
    if (v2 && (uint32_t)get_saved_state_reg(state, 5)) return -95;
    if (offset == -1) positioned = false;

    int error;
    user_ssize_t amount = 0;
    if (count == 0) {
        /* Darwin vector entry points require at least one slot. Its scalar
         * entry points still check the descriptor on a zero-byte request. */
        if (reading && positioned) {
            struct pread_nocancel_args args = {.fd=fd,.offset=offset};
            error = pread_nocancel(p, &args, &amount);
        } else if (reading) {
            struct read_nocancel_args args = {.fd=fd};
            error = read_nocancel(p, &args, &amount);
        } else if (positioned) {
            struct pwrite_nocancel_args args = {.fd=fd,.offset=offset};
            error = pwrite_nocancel(p, &args, &amount);
        } else {
            struct write_nocancel_args args = {.fd=fd};
            error = write_nocancel(p, &args, &amount);
        }
    } else if (reading && positioned) {
        struct preadv_nocancel_args args = {.fd=fd,.iovp=iov,.iovcnt=(int)count,.offset=offset};
        error = sys_preadv_nocancel(p, &args, &amount);
    } else if (reading) {
        struct readv_nocancel_args args = {.fd=fd,.iovp=iov,.iovcnt=(int)count};
        error = readv_nocancel(p, &args, &amount);
    } else if (positioned) {
        struct pwritev_nocancel_args args = {.fd=fd,.iovp=iov,.iovcnt=(int)count,.offset=offset};
        error = sys_pwritev_nocancel(p, &args, &amount);
    } else {
        struct writev_nocancel_args args = {.fd=fd,.iovp=iov,.iovcnt=(int)count};
        error = writev_nocancel(p, &args, &amount);
    }
    return error ? -rd_linux_errno(error) : amount;
}
