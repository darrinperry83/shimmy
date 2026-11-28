/* Linux futex keys use the XNU task map or the backing object's identity.
 * Native msleep asserts the wait before releasing the queue mutex. */
#include <vm/vm_map_xnu.h>

enum {
    RD_FUTEX_WAIT = 0,
    RD_FUTEX_WAKE = 1,
    RD_FUTEX_WAIT_BITSET = 9,
    RD_FUTEX_WAKE_BITSET = 10,
    RD_FUTEX_PRIVATE = 128,
    RD_FUTEX_REALTIME = 256,
};

static LCK_GRP_DECLARE(rd_futex_group, "rd_linux_futex");
static LCK_MTX_DECLARE(rd_futex_lock, &rd_futex_group);

struct rd_futex_key {
    vm_map_t map;
    uint64_t object;
    uint64_t offset;
};

struct rd_futex_waiter {
    struct rd_futex_waiter *next;
    struct rd_futex_key key;
    uint32_t mask;
    bool notified;
};

static struct rd_futex_waiter *rd_futex_waiters;

static int
rd_futex_key(user_addr_t address, bool private, struct rd_futex_key *key)
{
    vm_map_t map = current_map();
#if HAS_MTE || HAS_MTE_EMULATION_SHIMS
    address = vm_map_strip_addr(map, address);
#endif
    if (private) {
        *key = (struct rd_futex_key){.map = map, .offset = address};
        return 0;
    }
    vm_page_info_basic_data_t page;
    mach_msg_type_number_t count = VM_PAGE_INFO_BASIC_COUNT;
    if (vm_map_page_info(map, address, VM_PAGE_INFO_BASIC, (vm_page_info_t)&page, &count) != KERN_SUCCESS ||
        !page.object_id) {
        return EFAULT;
    }
    *key = (struct rd_futex_key){.object = page.object_id, .offset = page.offset};
    return 0;
}

static bool
rd_futex_key_equal(const struct rd_futex_key *a, const struct rd_futex_key *b)
{
    return a->map == b->map && a->object == b->object && a->offset == b->offset;
}

static int
rd_futex_wake(const struct rd_futex_key *key, uint32_t mask, int limit)
{
    int count = 0;
    for (struct rd_futex_waiter *w = rd_futex_waiters; w && count < limit; w = w->next) {
        if (rd_futex_key_equal(&w->key, key) && (w->mask & mask) && !w->notified &&
            thread_wakeup_one(w) == KERN_SUCCESS) {
            w->notified = true;
            count++;
        }
    }
    return count;
}

static void
rd_futex_now(bool realtime, struct timespec *now)
{
    if (realtime) {
        nanotime(now);
    } else {
        nanouptime(now);
    }
}

int
rd_linux_futex(struct proc *p, user_addr_t address, uint32_t op, int32_t value,
    user_addr_t timeout, uint32_t bitset, int32_t *result)
{
    (void)p;
    bool realtime = (op & RD_FUTEX_REALTIME) != 0;
    bool private = (op & RD_FUTEX_PRIVATE) != 0;
    uint32_t command = op & ~(RD_FUTEX_PRIVATE | RD_FUTEX_REALTIME);
    bool wait = command == RD_FUTEX_WAIT || command == RD_FUTEX_WAIT_BITSET;
    bool masked = command == RD_FUTEX_WAIT_BITSET || command == RD_FUTEX_WAKE_BITSET;
    uint32_t mask = masked ? bitset : UINT32_MAX;
    if ((address & 3) || !mask) {
        return EINVAL;
    }
    if ((!wait && command != RD_FUTEX_WAKE && command != RD_FUTEX_WAKE_BITSET) ||
        (realtime && command != RD_FUTEX_WAIT_BITSET)) {
        return ENOTSUP;
    }

    struct timespec target = {};
    if (wait && timeout) {
        struct { int64_t sec, nsec; } when;
        if (copyin(timeout, &when, sizeof(when))) return EFAULT;
        if (when.sec < 0 || when.nsec < 0 || when.nsec >= NSEC_PER_SEC) return EINVAL;
        /* Bound conversion before native msleep's nanosecond multiplication. */
        target.tv_sec = MIN(when.sec, INT64_MAX / NSEC_PER_SEC);
        target.tv_nsec = when.nsec;
        if (command == RD_FUTEX_WAIT) {
            struct timespec now;
            rd_futex_now(false, &now);
            target.tv_sec += now.tv_sec;
            target.tv_nsec += now.tv_nsec;
            if (target.tv_nsec >= NSEC_PER_SEC) {
                target.tv_sec++;
                target.tv_nsec -= NSEC_PER_SEC;
            }
        }
    }

    *result = 0;
    int error = 0;
    lck_mtx_lock(&rd_futex_lock);
    if (wait) {
        uint32_t observed;
        if (copyin(address, &observed, sizeof(observed))) {
            error = EFAULT;
            goto out;
        }
        if (observed != (uint32_t)value) {
            error = EAGAIN;
            goto out;
        }
    }

    struct rd_futex_key key;
    error = rd_futex_key(address, private, &key);
    if (error) goto out;
    if (!wait) {
        /* Legacy FUTEX_WAKE selects the first waiter even for counts <= 0. */
        *result = rd_futex_wake(&key, mask, MAX(value, 1));
        goto out;
    }

    struct rd_futex_waiter waiter = {.next = rd_futex_waiters, .key = key, .mask = mask};
    rd_futex_waiters = &waiter;
    do {
        struct timespec relative;
        if (timeout) {
            struct timespec now;
            rd_futex_now(realtime, &now);
            if (target.tv_sec < now.tv_sec ||
                (target.tv_sec == now.tv_sec && target.tv_nsec <= now.tv_nsec)) {
                error = ETIMEDOUT;
                break;
            }
            relative.tv_sec = target.tv_sec - now.tv_sec;
            relative.tv_nsec = target.tv_nsec - now.tv_nsec;
            if (relative.tv_nsec < 0) {
                relative.tv_sec--;
                relative.tv_nsec += NSEC_PER_SEC;
            }
            if (relative.tv_sec > INT_MAX) {
                relative.tv_sec = INT_MAX;
                relative.tv_nsec = 0;
            }
        }
        error = msleep(&waiter, &rd_futex_lock, PWAIT | PCATCH, "linux_futex",
            timeout ? &relative : NULL);
    } while (!error && !waiter.notified);
    struct rd_futex_waiter **link = &rd_futex_waiters;
    while (*link != &waiter) {
        assert(*link);
        link = &(*link)->next;
    }
    *link = waiter.next;
    if (waiter.notified) error = 0;
    else if (error == EWOULDBLOCK) error = ETIMEDOUT;
    else if (error == ERESTART) error = EINTR;
out:
    lck_mtx_unlock(&rd_futex_lock);
    return error;
}
