/* XNU sets a real I/O tier. Keep the original Linux encoding on each thread
 * because multiple encodings can have the same native scheduling effect. */
enum {
    RD_IOPRIO_BE = 2 << 13,
    RD_IOPRIO_IDLE = 3 << 13,
    RD_IOPRIO_CLASS_SHIFT = 13,
    RD_IOPRIO_LEVEL_MASK = 7,
};

static int
rd_linux_ioprio_policy(uint32_t priority)
{
    if (priority >= RD_IOPRIO_IDLE && priority <= (RD_IOPRIO_IDLE | RD_IOPRIO_LEVEL_MASK))
        return IOPOL_THROTTLE;
    switch (priority) {
    case 0: return IOPOL_IMPORTANT; /* Native default as resolved by iopolicysys_disk. */
    case RD_IOPRIO_BE | 4: return IOPOL_STANDARD;
    case RD_IOPRIO_BE | 7: return IOPOL_UTILITY;
    default: return -1;
    }
}

static void
rd_linux_ioprio_apply(thread_t thread, uint32_t priority, int policy)
{
    proc_set_thread_policy(thread, TASK_POLICY_INTERNAL, TASK_POLICY_IOPOL, policy);
    struct uthread *ut = get_bsdthread_info(thread);
    ut->rd_linux_ioprio = priority;
}

void
rd_linux_ioprio_inherit(thread_t target)
{
    struct uthread *source = get_bsdthread_info(current_thread());
    uint32_t priority = source->rd_linux_ioprio;
    if (source->rd_linux_enabled && priority)
        rd_linux_ioprio_apply(target, priority, rd_linux_ioprio_policy(priority));
}

int
rd_linux_ioprio(proc_t p, int which, pid_t who, uint32_t priority, bool setting, int32_t *result)
{
    if (which < 1 || which > 3 || who < 0)
        return EINVAL;
    struct uthread *ut = get_bsdthread_info(current_thread());
    pid_t self = (pid_t)os_atomic_load(&ut->rd_linux_tid, acquire);
    if (!self)
        self = rd_linux_pid_public(p, proc_getpid(p));
    if (which != 1 || (who && who != self))
        return ENOTSUP;
    if (!setting) {
        *result = (int32_t)ut->rd_linux_ioprio;
        return 0;
    }
    int policy = rd_linux_ioprio_policy(priority);
    if (policy < 0) {
        unsigned class = priority >> RD_IOPRIO_CLASS_SHIFT;
        if (class < 1 || class > 3)
            return EINVAL;
        return class == 1 && !kauth_cred_issuser(kauth_cred_get()) ? EPERM : ENOTSUP;
    }
    rd_linux_ioprio_apply(current_thread(), priority, policy);
    return 0;
}
