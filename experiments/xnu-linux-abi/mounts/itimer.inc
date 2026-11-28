/* Linux timeval uses signed 64-bit seconds and microseconds on arm64. */
struct rd_itimer_value { int64_t sec, usec; };
struct rd_itimer { struct rd_itimer_value interval, value; };
_Static_assert(sizeof(struct rd_itimer) == 32, "Linux arm64 itimerval layout");

static int
rd_linux_itimer_copyin(user_addr_t address, struct itimerval *timer)
{
    struct rd_itimer input;
    int error = copyin(address, &input, sizeof(input));
    if (error) return error;
    if (input.interval.sec < 0 || input.value.sec < 0 || input.interval.usec < 0 ||
        input.interval.usec >= 1000000 || input.value.usec < 0 || input.value.usec >= 1000000) return EINVAL;
    timer->it_value.tv_sec = input.value.sec;
    timer->it_value.tv_usec = (int32_t)input.value.usec;
    timer->it_interval.tv_sec = input.interval.sec;
    timer->it_interval.tv_usec = (int32_t)input.interval.usec;
    return 0;
}

static int
rd_linux_itimer_copyout(const struct itimerval *timer, user_addr_t address)
{
    struct rd_itimer output = {
        .interval = {timer->it_interval.tv_sec, timer->it_interval.tv_usec},
        .value = {timer->it_value.tv_sec, timer->it_value.tv_usec},
    };
    return copyout(&output, address, sizeof(output));
}

static struct itimerval rd_itimer_read_locked(struct proc *, unsigned);
static int rd_setitimer(struct proc *, struct setitimer_args *, int32_t *, bool);

int rd_linux_interval_timer(proc_t, bool, unsigned, user_addr_t, user_addr_t);
int
rd_linux_interval_timer(proc_t p, bool write, unsigned which, user_addr_t value, user_addr_t former)
{
    if (which > ITIMER_PROF) return EINVAL;
    if (write) {
        struct setitimer_args args = {.which = which, .itv = value, .oitv = former};
        int32_t retval = 0;
        return rd_setitimer(p, &args, &retval, true);
    }
    proc_spinlock(p);
    struct itimerval timer = rd_itimer_read_locked(p, which);
    proc_spinunlock(p);
    return rd_linux_itimer_copyout(&timer, value);
}
