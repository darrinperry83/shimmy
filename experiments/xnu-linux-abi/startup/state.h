/* Private sidecar. Existing proc/task/thread field offsets are retained. */
#include <kern/locks.h>
#include <os/refcnt.h>
struct rd_linux_mm_state {
    lck_mtx_t lock;
    os_refcnt_t refs;
    uint64_t base,current;
    unsigned mdwe;
};
struct rd_linux_proc_state {
    lck_mtx_t heap_lock;
    struct rd_linux_mm_state *mm;
    uint64_t signal_trampoline,signal_restorer[32],signal_flags[32],signal_masks[32];
};
void rd_linux_state_fork(struct proc *, struct proc *);
void rd_linux_state_free(struct proc *);
void rd_linux_machine_exec(thread_t, bool, uint64_t);
void rd_linux_machine_set_clear_tid(thread_t, uint64_t);
uint64_t rd_linux_machine_clear_tid(thread_t);
void rd_linux_machine_set_mask(thread_t, uint64_t);
uint64_t rd_linux_machine_mask(thread_t);

int rd_linux_sigreturn(struct proc *);
