static int rd_pipe_create(proc_t, int32_t *, bool, bool, bool, user_addr_t);

/* Darwin returns the pair in registers. Linux uses the same native pipe
 * objects, with the pair copied to user memory before publishing either FD. */
int
pipe(proc_t p, __unused struct pipe_args *uap, int32_t *retval)
{
    return rd_pipe_create(p, retval, false, false, false, USER_ADDR_NULL);
}

int
rd_linux_pipe2(proc_t p, user_addr_t address, uint32_t flags)
{
    const uint32_t nonblock = 0x800, cloexec = 0x80000;
    if (flags & ~(nonblock | cloexec))
        return EINVAL;
    int32_t pair[2];
    return rd_pipe_create(p, pair, flags & nonblock, flags & cloexec, true, address);
}
