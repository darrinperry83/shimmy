# Shared VM and vfork work in progress

The target is genuine CLONE_VM | CLONE_VFORK for original Arch glibc and systemd.
Ordinary COW fork is not a substitute: the child must write the parent's spawn
error field, and parent wakeup must follow exec commitment or child exit. The
current kernel still rejects this clone; no shared-VM implementation is claimed.

## Executable contract

`verify.py` builds `probe.c` plus `clone.S` against the pinned glibc image and
runs that exact ELF on Linux. `diagnose_vm.py` deploys the hashed ELF and native
supervisor to the guarded APFS VM root. It requires root and UID 65534 passes,
retains failure output, checks native COW isolation, and checks domain cleanup.
It returns nonzero while clone remains unsupported and is deliberately absent
from the passing qualification batch until implemented.

The clone trampoline supplies a separate aligned stack and SIGCHLD. Cases:

1. Child mutates a private mapping, creates another mapping, removes a page,
   extends the program break, and delays before exit(37). Parent checks shared
   bytes, new mapping accessibility, ENOMEM protecting the removed page, the
   shared break value, and that clone waited for the child's delayed write.
2. Child execs the same unmodified ELF in a new mode. The new image blocks on an
   inherited pipe until the parent resumes and writes a token. WNOHANG must
   report the live child, then wait must report exit(42). This proves exec wakes
   the parent before child exit, without relying on a scheduling delay.
3. Failed exec leaves ENOENT in shared memory; exit(127) wakes the parent.
4. Child sends itself SIGKILL; parent resumes and reaps signal 9.

## Required native lifecycle changes

The pinned sources are xnu-12377.121.6. `bsd/kern/kern_fork.c` creates a separate
native task/thread and copies state before releasing the child's return wait.
`osfmk/kern/task.c:task_create_internal` currently calls vm_map_fork for inherited
memory. A real CLONE_VM implementation must reference the same canonical map,
not copy page contents or remap a few buffers. Native task/thread identity,
scheduling, IPC spaces, credentials, and CPU accounting stay separate.

A private map-sharing record is needed; it must not change stock task/thread
field offsets. Both normal termination and exec's task halt call
vm_map_terminate(task->map). The map must survive until its final attached user
leaves. An exiting borrower must never clear the parent's ranges or owning_task.
Owner termination while a borrower remains must also preserve the map. The
record needs distinct attachment, final task teardown, and parent-wait lifetime;
a child can exec/exit before the parent's fork function returns. Do not hold a
native proc reference while waiting: exec drains proc references.

vm_map_setup currently asserts one owning_task. task_deallocate_internal asserts
that task->ledger equals map->pmap->ledger. Those are real ownership assumptions,
not assertions to disable globally. Sharing the complete task ledger would also
share CPU/energy counters and double-roll up accounting. Audit memory ownership
separately from per-task scheduling/accounting. Retain the map's owner lifetime,
including abnormal parent termination, and qualify cleanup and failed creation.
The VMAPPLE proof does not qualify physical MTE fault delivery or Apple driver
resource ownership for shared task maps.

The Linux sidecar also holds heap_base/heap_current separately per process.
Those values need a shared, independently referenced VM-state object under
CLONE_VM, while signal dispositions, pending queues, PDEATHSIG, and PID-domain
state remain per-process. Merely sharing the native map would fail the brk case.
Exec must detach the old VM state only after commitment; failed exec keeps it.
The current heap_lock also protects signal state, so it cannot simply become a
shared lock or imply the entire process sidecar should be shared.

Accept only implemented clone flag combinations and require the replacement
stack for the vfork path. glibc currently falls back from clone3 ENOSYS to legacy
clone. Nested sharing, other CLONE_VM combinations, pidfds and Linux threads
remain separate contracts; never report them working through this one probe.

Before enabling the new path, add abnormal owner termination, repeated exec/exit,
creation rollback, memory-ledger lifetime, parent/child signal state separation,
and live-record cleanup checks. Then rerun original posix_spawn, the regression
batch, and unmodified systemd. All existing full-init flags remain false.
