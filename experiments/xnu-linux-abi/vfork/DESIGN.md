# Shared VM and vfork work in progress

The target is genuine CLONE_VM | CLONE_VFORK for original Arch glibc and systemd.
Ordinary COW fork is not a substitute: the child must write the parent's spawn
error field, and parent wakeup must follow exec commitment or child exit. The
experimental path is enabled only through `kern.rdxnu_linux_vfork=1`; the
default remains disabled pending abnormal-owner and accounting qualification.

## Executable contract

`verify.py` builds `probe.c` plus `clone.S` against the pinned glibc image and
runs that exact ELF on Linux. `diagnose_vm.py` deploys the hashed ELF and native
supervisor to the guarded APFS VM root. It requires root and UID 65534 passes,
retains failure output, checks native COW isolation, and checks domain cleanup.
It returns nonzero if any contract fails. `--enable-vfork` temporarily enables
the experimental path and restores its previous setting even after a failure.
The standard qualification batch runs only the ordinary-fork prerequisite; a
separate shared-vfork run is required to qualify that experimental path.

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

The ordinary-fork control runs first: child and parent grow their own breaks,
private bytes remain COW, and the parent shrinks back to its original break.
`--mm-only` runs this prerequisite without claiming vfork support.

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

The Linux sidecar now owns an independently referenced VM bookkeeping object
containing the heap base/current values and its own mutex. Ordinary fork copies
those values into a fresh object. The implemented CLONE_VM path retains the same object,
while signal dispositions, pending queues, PDEATHSIG, and PID-domain state
remain per-process. Merely sharing the native map would fail the brk case.
Exec must detach the old VM state only after commitment; failed exec keeps it.
The process-side heap_lock is retained separately for the existing disposition
copy synchronization; the entire process sidecar must not become shared.
`diagnose_vm.py --mm-only` checks independent break values and COW bytes across
ordinary fork, parent growth/shrink, native COW behavior, root/nonroot execution,
and zero live bookkeeping objects after cleanup. This is a prerequisite gate,
not a shared-VM pass.

Accept only implemented clone flag combinations and require the replacement
stack for the vfork path. glibc currently falls back from clone3 ENOSYS to legacy
clone. Nested sharing, other CLONE_VM combinations and pidfds remain separate
contracts. Thread creation has its own fixture in `threads/`.

Before enabling the new path, add abnormal owner termination, repeated exec/exit,
creation rollback, memory-ledger lifetime, parent/child signal state separation,
and live-record cleanup checks. Then rerun original posix_spawn, the regression
batch, and unmodified systemd. All existing full-init flags remain false.


## Current implementation

`vfork_prepare.py` composes the final mounts overlay. A private registry in
`vfork/native.inc` holds the canonical map and its original owning task while a
separate native child task borrows that map. It never changes stock structure
layouts or shares CPU/energy ledgers. Only registered borrowers bypass the
single-owner setup/assertions; ordinary Darwin and Linux COW forks keep the
native map-copy path. Committed child exec and child termination detach and wake
the parent. Final task destruction clears the weak borrower key before reuse.

The gate accepts legacy clone flags `0x4111` and an aligned nonzero replacement
stack. Each calling thread waits for its own child. Sibling threads can run
and launch their own children using the same native map. When the owner halts,
the map stays live until the last child or outstanding fork reservation
releases it. A terminating caller can leave its wait while the child keeps
the map reference. The wait holds no proc reference, so native exec can drain
references normally.

The fixture repeats all four child outcomes three times, checks separate signal
masks/dispositions, and forces failed native fork creation with an unprivileged
NPROC soft limit of zero. The native supervisor supplies a finite inherited hard
limit so Darwin does not clamp an inherited root infinity during restoration.
It also checks two concurrent borrowers, libc posix_spawn success and failure
with a live sibling thread, and two borrowers surviving termination of their
owner. All native map-bookkeeping, domain and vfork-record counts must return
to zero. The experimental gate remains off by default pending physical-driver
and MTE accounting qualification.
