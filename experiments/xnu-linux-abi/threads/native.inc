/* Linux threads use the current XNU task, with one native thread per TID. */
#include <mach/thread_act.h>

enum {
    RD_CLONE_VM = 0x100,
    RD_CLONE_FS = 0x200,
    RD_CLONE_FILES = 0x400,
    RD_CLONE_SIGHAND = 0x800,
    RD_CLONE_THREAD = 0x10000,
    RD_CLONE_SYSVSEM = 0x40000,
    RD_CLONE_SETTLS = 0x80000,
    RD_CLONE_PARENT_SETTID = 0x100000,
    RD_CLONE_CHILD_CLEARTID = 0x200000,
    RD_CLONE_DETACHED = 0x400000,
    RD_CLONE_CHILD_SETTID = 0x1000000,
    RD_FUTEX_TID_MAX = 0x3fffffff,
};

static pid_t
rd_linux_thread_id(proc_t p, struct uthread *ut)
{
    uint32_t tid = os_atomic_load(&ut->rd_linux_tid, acquire);
    return tid ? (pid_t)tid : rd_linux_pid_public(p, proc_getpid(p));
}

static int64_t
rd_linux_thread_clone(proc_t p, arm_saved_state_t *state, uint64_t flags)
{
    const uint64_t required = RD_CLONE_VM | RD_CLONE_FS | RD_CLONE_FILES |
        RD_CLONE_SIGHAND | RD_CLONE_THREAD;
    const uint64_t supported = required | RD_CLONE_SYSVSEM | RD_CLONE_SETTLS |
        RD_CLONE_PARENT_SETTID | RD_CLONE_CHILD_CLEARTID | RD_CLONE_CHILD_SETTID |
        RD_CLONE_DETACHED; /* Legacy clone(2) ignores this bit. */
    if ((flags & required) != required || (flags & 0xff)) {
        return -22;
    }
    if (flags & ~supported) {
        return -95;
    }

    user_addr_t stack = get_saved_state_reg(state, 1);
    user_addr_t parent_tid = get_saved_state_reg(state, 2);
    uint64_t tls = get_saved_state_reg(state, 3);
    user_addr_t child_tid = get_saved_state_reg(state, 4);
    if (!stack || (stack & 15) || stack >= MACH_VM_MAX_ADDRESS) {
        return -22;
    }
    struct uthread *parent = current_uthread();
    int error = rd_cg_thread_charge(p);
    if (error) {
        return -rd_linux_errno(error);
    }
    thread_t thread = THREAD_NULL;
    kern_return_t kr = thread_create_immovable(proc_task(p), &thread);
    if (kr != KERN_SUCCESS) {
        rd_cg_thread_uncharge(p);
        return -11;
    }
    struct uthread *child = get_bsdthread_info(thread);
    os_atomic_store(&child->rd_linux_pids_charged, 1, release);
    error = EAGAIN;
    uint64_t native_id = thread_tid(thread);
    if (native_id <= RD_FUTEX_TID_MAX - PID_MAX &&
        thread_dup(thread) == KERN_SUCCESS) {
        uint32_t tid = (uint32_t)native_id + PID_MAX;
        arm_saved_state_t *regs = get_user_regs(thread);
        set_saved_state_sp(regs, stack);
        set_user_saved_state_reg(regs, 0, 0);
        child->rd_linux_tls = (flags & RD_CLONE_SETTLS) ? tls : parent->rd_linux_tls;
        child->rd_linux_mask = parent->rd_linux_mask;
        rd_linux_ioprio_inherit(thread);
        child->uu_sigmask = parent->uu_sigmask;
        child->rd_linux_enabled = 1;
        error = 0;
        if ((flags & RD_CLONE_PARENT_SETTID) && copyout(&tid, parent_tid, sizeof(tid))) {
            error = EFAULT;
        }
        if (!error) {
            if (flags & RD_CLONE_CHILD_SETTID) {
                (void)copyout(&tid, child_tid, sizeof(tid));
            }
            child->rd_linux_clear_tid = (flags & RD_CLONE_CHILD_CLEARTID) ? child_tid : 0;
            os_atomic_store(&child->rd_linux_tid, tid, release);
            if (thread_resume(thread) == KERN_SUCCESS) {
                thread_deallocate(thread);
                return tid;
            }
            error = EAGAIN;
        }
    }
    if (os_atomic_xchg(&child->rd_linux_pids_charged, 0, acq_rel)) {
        rd_cg_thread_uncharge(p);
    }
    thread_terminate(thread);
    thread_deallocate(thread);
    return -rd_linux_errno(error);
}

static void
rd_linux_thread_clear_tid(proc_t p, struct uthread *ut)
{
    user_addr_t address = ut->rd_linux_clear_tid;
    ut->rd_linux_clear_tid = 0;
    if (!address) {
        return;
    }
    /* A successful join may observe zero before it enters the kernel. */
    os_atomic_thread_fence(release);
    if (address & 3) {
        uint32_t zero = 0;
        (void)copyout(&zero, address, sizeof(zero));
    } else if (!copyout_atomic32(0, address)) {
        int32_t unused;
        (void)rd_linux_futex(p, address, 1, 1, 0, 0, &unused);
    }
}

static bool
rd_linux_thread_dispatch(proc_t p, arm_saved_state_t *state, uint64_t nr, int64_t *value)
{
    struct uthread *ut = current_uthread();
    if (nr == 178 || nr == 96) {
        if (nr == 96) {
            rd_linux_machine_set_clear_tid(current_thread(), get_saved_state_reg(state, 0));
        }
        *value = rd_linux_thread_id(p, ut);
        return true;
    }
    if (nr == 220) {
        uint64_t flags = get_saved_state_reg(state, 0);
        if (flags & RD_CLONE_THREAD) {
            *value = rd_linux_thread_clone(p, state, flags);
            return true;
        }
    }
    if (nr == 93 || nr == 94) {
        rd_linux_thread_clear_tid(p, ut);
        if (nr == 93) {
            /* The native last-thread path exits and reaps the process. */
            ut->rd_linux_thread_exit_status = 1 + (get_saved_state_reg(state, 0) & 255);
            thread_terminate(current_thread());
            thread_exception_return();
        }
    }
    return false;
}
