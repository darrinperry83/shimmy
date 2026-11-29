# Native process handles

This batch implements the core Linux pidfd ABI over XNU process identities,
native file descriptions, child lists and exit/reap publication. Root and UID
65534 runtime tests pass on `3F1B991F-22DC-3B7D-933B-D06E401EC776`, including
native COW controls and zero pidfd counts after cleanup. See
[evidence.json](evidence.json). All 19 qualification groups pass with zero
final domain, VM, vfork, pidfd, memfd and socket counters. Full systemd init
boot is not established: service executors next require `close_range()`.

A file description owns a native PID and process unique ID. No proc reference
survives a syscall, so a handle cannot hold up exec's reference drain. Open takes
a temporary live or zombie reference, registers the observer before releasing
it, and sets close-on-exec. Duplicates and fork share the native fileglob.

Exit readiness is published after native SZOMB assignment; reap publishes the
terminal state before removal from the native PID table. A private registry
connects those events to native select/knote wait queues. It never holds the
registry lock over proc lookup or child waiting. The pidfd live counter checks
final file-description cleanup, independently of descriptor aliases.

`waitid(P_PIDFD)` uses the native wait implementation with an additional unique
identity filter under its existing child/reap lock, including after each sleep
restart. Ordinary native wait callers pass no identity restriction. A stale
handle cannot select a newly-created child reusing the numeric PID. Signals
resolve and validate the identity under a temporary proc reference and use
native permission checks; they do not re-look-up the target by PID to deliver.

The filesystem view follows Linux's pre-pidfs anonymous-inode ABI: fstatfs
reports ANON_INODE_FS_MAGIC, not a pretend mounted pidfs. Systemd's newer pidfs
ioctls remain unsupported and use its documented fdinfo fallback. The procfs
fdinfo node exposes native process identity and reap state. General fdinfo for
other descriptor classes, pidfd_getfd, supplied siginfo, namespace ioctls and
Linux thread handles remain separate work.

`verify.py` runs the same glibc-linked fixture on pinned Linux userspace, as root
and UID 65534. The reference kernel is recorded separately because a container
image does not pin its host kernel. `diagnose_vm.py` checks the live custom XNU
identity/source audit and guarded APFS root before deploying those exact bytes.
The native supervisor initializes procfs within the owned test domain while
privileged, then drops credentials for the unprivileged run. Cleanup removes
only the test's procfs mount. Native COW control runs independently.

The fixture covers invalid arguments/descriptors, close-on-exec, read/write
errors, metadata, same-process identity, signal-zero checks, descriptor aliases,
exec survival, nonblocking/WNOHANG/WNOWAIT waits, native poll/epoll wakeups, an
already-zombie target, reap visibility, stale-handle errors and SIGKILL delivery.
Linux 6.8 reports POLLIN after reap; newer kernels additionally report POLLHUP.
The shared assertion requires POLLIN and records the exact flags separately.

A pidfd epoll watch with no requested events reports hangup at reap. It stays
quiet while the child is an unreaped zombie. This is the watch used by
systemd's service FD store. `F_DUPFD_QUERY` compares native open file
descriptions under the caller's descriptor-table lock, so independently opened
pidfds for the same native process remain distinct.

Upstream references: [Linux pidfd open](https://github.com/torvalds/linux/blob/v6.18/kernel/pid.c)
and [systemd v262.2 pidfd handling](https://github.com/systemd/systemd/blob/v262.2/src/basic/pidfd-util.c).
