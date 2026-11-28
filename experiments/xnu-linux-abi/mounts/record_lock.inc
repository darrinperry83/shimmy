/* Linux arm64 flock and the native XNU flock have different field order and
 * lock type values. The native descriptor and vnode still own each lock. */
struct rd_linux_flock {
    int16_t type, whence;
    int32_t padding;
    int64_t start, length;
    int32_t pid, trailing_padding;
};
_Static_assert(sizeof(struct rd_linux_flock) == 32, "Linux arm64 flock layout");

pid_t rd_linux_pid_public(proc_t, pid_t);
static int
rd_flock_copyin(user_addr_t address, int command, struct flock *out)
{
    struct rd_linux_flock input;
    int error = copyin(address, &input, sizeof(input));
    if (error) return error;
    if ((command == F_OFD_SETLK || command == F_OFD_SETLKW || command == F_OFD_GETLK) && input.pid) return EINVAL;
    if (input.whence < SEEK_SET || input.whence > SEEK_END) return EINVAL;
    switch (input.type) {
    case 0: out->l_type = F_RDLCK; break;
    case 1: out->l_type = F_WRLCK; break;
    case 2: out->l_type = F_UNLCK; break;
    default: return EINVAL;
    }
    if (out->l_type == F_UNLCK && (command == F_GETLK || command == F_OFD_GETLK)) return EINVAL;
    out->l_whence = input.whence;
    out->l_start = input.start;
    out->l_len = input.length;
    return 0;
}

static int
rd_flock_copyout(proc_t p, const struct flock *lock, user_addr_t address)
{
    // Linux only overwrites l_type when there is no conflicting lock.
    if (lock->l_type == F_UNLCK) {
        int16_t type = 2;
        return copyout(&type, address, sizeof(type));
    }
    struct rd_linux_flock output = {
        .type = lock->l_type == F_RDLCK ? 0 : 1,
        .whence = lock->l_whence,
        .start = lock->l_start,
        .length = lock->l_len,
        .pid = lock->l_pid > 0 ? rd_linux_pid_public(p, lock->l_pid) : lock->l_pid,
    };
    return copyout(&output, address, sizeof(output));
}

int rd_linux_record_lock(proc_t, int, unsigned, user_addr_t);
int
rd_linux_record_lock(proc_t p, int fd, unsigned command, user_addr_t address)
{
    struct fcntl_nocancel_args args = {.fd = fd, .arg = address};
    switch (command) {
    case 5: args.cmd = F_GETLK; break;
    case 6: args.cmd = F_SETLK; break;
    case 7: args.cmd = F_SETLKW; break;
    case 36: args.cmd = F_OFD_GETLK; break;
    case 37: args.cmd = F_OFD_SETLK; break;
    case 38: args.cmd = F_OFD_SETLKW; break;
    default: return EINVAL;
    }
    int32_t retval = 0;
    return rd_fcntl(p, &args, &retval, true);
}
