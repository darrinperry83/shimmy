# Native cgroup2 foundation

This backend keeps hierarchy metadata alongside the existing owned-domain
index. XNU's process table, unique identities, fork, exec and exit hooks remain
authoritative. It adds no scheduler and no second process table.

The filesystem is a native VFS (`rdcgroup`, exposed to Linux as `cgroup2`).
Native mount authorization, publication, vnode references, credentials, read-only
flags and unmount checks apply. Each owned domain has an independent hierarchy;
native root retains inspection and cleanup access. Mounts hold domain references.

Implemented candidates cover directories, process membership, fork inheritance,
exec preservation, removal checks, live `cgroup.events` population counts,
`cgroup.stat`, `/proc/PID/cgroup`, filesystem magic and mount reporting.
`cgroup.controllers` lists the available `pids` controller. Threaded cgroups
and per-thread migration remain unimplemented. `cgroup.threads` returns an
unsupported error.
Hierarchy capacity is currently bounded to 1,024 live or retained group records.

Run `python3 cgroup/verify.py --linux-reference` from the ABI directory to compile
the identical raw Linux ELF and run it on the pinned Linux reference. Its native
supervisor uses a disposable chroot and owned domain; the Linux reference uses
private mount/cgroup namespaces. `python3 cgroup/diagnose_vm.py` requires the
running VM to match the compiled source audit and fixture hashes before testing.

A successful fixture qualifies its exercised hierarchy contracts only. Full
systemd unit boot and enforcement require separate tests and remain false until
recorded otherwise.

## Population notifications

The mount profile adds native descriptors for inotify watches on owned
`cgroup.events` files with `IN_MODIFY`. Watches use domain identity, monotonic
group identity and mount epoch; they do not pin directory vnodes or poll files.
Membership updates maintain subtree population and increment an event generation
on empty/nonempty transitions. Fork, migration, exit and failed-fork cleanup
update the same index; notifications run after releasing membership/tree locks.
The generation preserves observable changes when a group becomes populated and
empty again before a watcher reads.

Descriptors use XNU file operations, wait queues and knotes for read, nonblocking
read, descriptor aliases, epoll readiness and `FIONREAD`. Removal queues
`IN_IGNORED`; final hierarchy unmount retires its watches. Each descriptor has a
256-record queue and at most 256 watches. Unsupported filesystems, directory
watches and event masks return an unsupported error. This is not general-purpose
inotify, and does not qualify timezone or service-directory watches.

Run `python3 cgroup/verify.py --notifications --linux-reference`, then
`python3 cgroup/diagnose_vm.py --notifications` on the matching audited candidate.
The notification fixture has separate output in `out/cgroup-notify`; it does not
replace the hierarchy-only fixture. Evidence qualifies only exercised behavior;
queue-pressure, one-shot and unmount event ordering need their own runtime gates.

The `--mount-topology --linux-reference` verifier and matching `--mount-topology`
VM diagnostic exercise sysfs → cgroup2 nesting through `/proc/self/fd` O_PATH
mount targets, fresh path lookups, writable group creation, parent EBUSY,
unmount exposure of the underlying sysfs inode, concurrent lookups and two
complete mount cycles. Static sysfs vnodes use a weak per-mount identity index
with native vnode generation checks; native reclamation removes entries and
normal unmount holds no additional use references. Intermediate lookup of a
mutating operation may traverse sysfs into a writable mounted child.

The sysfs mount topology regression is separate:
`python3 cgroup/verify.py --mount-topology --linux-reference`, followed by
`python3 cgroup/diagnose_vm.py --mount-topology` on its audited candidate.
It mounts cgroup2 through an O_PATH proc-fd target, verifies fresh path lookup,
creates and reads a group, exercises concurrent sysfs lookups, rejects unmount
of a parent with a child mount, and repeats teardown/remount. Static sysfs nodes
use a generation-checked weak vnode index; native reclamation clears entries.
No extra vnode use references pin these entries against normal unmount.
The tested checkpoint is recorded in `topology-evidence.json`. Original systemd
passes cgroup setup there, then stops at its unsupported realtime time-change
timerfd. This does not qualify full unit boot.

## CPU usage

`cpu.stat` reports user, system, and total CPU time from XNU Recount.
Parent totals include descendants. At migration or exit, the process's
elapsed time is charged to its former group and the group's ancestors.
That history survives removal of a child cgroup. Live samples use native
process identity and XNU's current task accounting. The file is available
independently of controller enablement. [Linux cgroup v2 CPU interface](https://docs.kernel.org/admin-guide/cgroup-v2.html#cpu-interface-files)

The Linux and XNU fixture covers a live worker, migration, exit, and removal
of a child cgroup with recorded usage. On XNU candidate `6AD42896`, the
original Arch `user@0.service` reported `CPUUsageNSec=33970000`, matching
`usage_usec 33970` in its cgroup. See
`out/checkpoints/6ad42896-9f4c-3b75-b579-8012521e9d62/service-health.log`.
All 49 VM qualification groups passed and the tracked resource counts
returned to zero. See `out/qualification/1795865094726547000`.

## Task limits

Enable `pids` in a parent's `cgroup.subtree_control` to expose `pids.max`,
`pids.current`, `pids.peak`, `pids.events` and `pids.events.local` in its
children. The controller checks the whole ancestry before allocating another
process or Linux clone thread. XNU's native process and thread lifetimes
release the charges. Process migration moves the entire thread group's
charge and can exceed a configured limit. Per-process charges remain until
reap, including for zombies. The event files expose counters. Inotify still
supports population events only.

The cgroup fixture tests controller enablement, nested limits, migration
above a lowered limit, process and thread rejection with `EAGAIN`, event
counters and release on exit. It also exercises the create/truncate open
flags that systemd uses on existing control files. [Linux cgroup v2 PID controller](https://docs.kernel.org/admin-guide/cgroup-v2.html#pid)

Run `python3 installer/iterate_vm.py check --mount-namespaces <manifest>
cgroup/tasksmax_check.sh` against the installed trial root. The transient
unit checks that systemd's `TasksMax=2` sets the actual cgroup limit and that
the kernel counts the running task.
