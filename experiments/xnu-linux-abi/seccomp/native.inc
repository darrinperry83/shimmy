#include <sys/wait.h>

struct rd_seccomp_filter {
    os_refcnt_t refs;
    struct rd_seccomp_filter *previous;
    uint32_t count;
    uint32_t cost;
    struct rd_sc_instruction *instructions;
};

extern uint64_t rd_linux_seccomp_live;
uint64_t rd_linux_seccomp_live;

static void
rd_seccomp_release(struct rd_seccomp_filter *filter)
{
    while (filter && !os_ref_release(&filter->refs)) {
        struct rd_seccomp_filter *previous = filter->previous;
        kfree_type(struct rd_sc_instruction, filter->count, filter->instructions);
        kfree_type(struct rd_seccomp_filter, filter);
        os_atomic_dec(&rd_linux_seccomp_live, relaxed);
        filter = previous;
    }
}

void
rd_seccomp_cleanup(struct uthread *ut)
{
    rd_seccomp_release(ut->rd_linux_seccomp);
    ut->rd_linux_seccomp = NULL;
}

void
rd_seccomp_inherit(struct uthread *source, struct uthread *target)
{
    if (source == target || !source->rd_linux_seccomp) return;
    assert(!target->rd_linux_seccomp);
    os_ref_retain(&source->rd_linux_seccomp->refs);
    target->rd_linux_seccomp = source->rd_linux_seccomp;
}

static int64_t
rd_seccomp_install(proc_t p, uint64_t flags, user_addr_t address)
{
    /* The initial contract synchronizes a single native thread. */
    if (flags & ~1ULL) return -22;
    if (!(os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_NO_NEW_PRIVS)) return -13;
    if (flags) {
        proc_lock(p);
        struct uthread *first = TAILQ_FIRST(&p->p_uthlist);
        bool single = first == current_uthread() && !TAILQ_NEXT(first, uu_list);
        proc_unlock(p);
        if (!single) return -95;
    }

    struct {
        uint16_t length;
        uint8_t padding[6];
        uint64_t instructions;
    } program;
    if (copyin(address, &program, sizeof(program))) return -14;
    uint32_t count = program.length;
    if (!count || count > RD_SC_MAX_INSNS) return -22;
    struct uthread *ut = current_uthread();
    struct rd_seccomp_filter *previous = ut->rd_linux_seccomp;
    uint32_t cost = count + (previous ? 4 + previous->cost : 0);
    if (cost > RD_SC_PATH_INSNS) return -12;

    struct rd_seccomp_filter *filter = kalloc_type(struct rd_seccomp_filter, Z_WAITOK | Z_ZERO);
    if (!filter) return -12;
    struct rd_sc_instruction *instructions = kalloc_type(struct rd_sc_instruction, count, Z_WAITOK);
    if (!instructions) {
        kfree_type(struct rd_seccomp_filter, filter);
        return -12;
    }
    int error = copyin(program.instructions, instructions, count * sizeof(*instructions));
    if (!error) {
        uint32_t *initialized = kalloc_type(uint32_t, count, Z_WAITOK);
        if (initialized) {
            error = rd_sc_validate(instructions, count, initialized);
            kfree_type(uint32_t, count, initialized);
        } else {
            error = ENOMEM;
        }
    }
    if (error) {
        kfree_type(struct rd_sc_instruction, count, instructions);
        kfree_type(struct rd_seccomp_filter, filter);
        return -rd_linux_errno(error);
    }
    os_ref_init(&filter->refs, NULL);
    filter->count = count;
    filter->instructions = instructions;
    filter->cost = cost;
    filter->previous = previous;
    os_atomic_inc(&rd_linux_seccomp_live, relaxed);
    ut->rd_linux_seccomp = filter;
    return 0;
}

static int64_t
rd_seccomp_syscall(proc_t p, arm_saved_state_t *state)
{
    uint64_t command = get_saved_state_reg(state, 0);
    uint64_t flags = get_saved_state_reg(state, 1);
    user_addr_t address = get_saved_state_reg(state, 2);
    if (command == 1) return rd_seccomp_install(p, flags, address);
    if (command == 2) {
        if (flags) return -22;
        uint32_t action;
        if (copyin(address, &action, sizeof(action))) return -14;
        return rd_sc_action_supported(action) ? 0 : -95;
    }
    return command == 0 ? -95 : -22;
}

static bool
rd_seccomp_check(proc_t p, arm_saved_state_t *state, uint64_t nr)
{
    const struct rd_seccomp_filter *filter = current_uthread()->rd_linux_seccomp;
    if (!filter) return false;
    struct rd_sc_data data = {
        .arch = RD_SC_ARCH_AARCH64,
        .nr = (int32_t)nr,
        .pc = get_saved_state_pc(state),
    };
    for (unsigned i = 0; i < 6; i++) data.args[i] = get_saved_state_reg(state, i);
    uint32_t result = RD_SC_ALLOW;
    for (; filter; filter = filter->previous) {
        uint32_t vote = rd_sc_evaluate(filter->instructions, &data);
        if ((int32_t)(vote & RD_SC_ACTION) < (int32_t)(result & RD_SC_ACTION)) result = vote;
    }
    switch (result & RD_SC_ACTION) {
    case RD_SC_ALLOW:
        return false;
    case RD_SC_ERRNO:
        set_saved_state_reg(state, 0, (uint64_t)-(int64_t)MIN(result & 0xffffU, 4095U));
        return true;
    case RD_SC_KILL_THREAD:
        current_uthread()->rd_linux_seccomp_signal = SIGSYS;
        thread_terminate(current_thread());
        thread_exception_return();
    default: {
        int unused = 0;
        exit1(p, W_EXITCODE(0, SIGSYS), &unused);
        thread_exception_return();
    }
    }
}
