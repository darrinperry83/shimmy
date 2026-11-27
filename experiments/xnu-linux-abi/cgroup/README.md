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
`cgroup.controllers` is empty. Resource limits are not advertised or enforced.
Threaded groups, delegation to non-root users, notifications, resource controllers
and complete cgroup ABI compatibility remain unimplemented. `cgroup.threads`
returns an unsupported error rather than presenting process IDs as thread IDs.
Hierarchy capacity is currently bounded to 1,024 live or retained group records.

Run `python3 cgroup/verify.py --linux-reference` from the ABI directory to compile
the identical raw Linux ELF and run it on the pinned Linux reference. Its native
supervisor uses a disposable chroot and owned domain; the Linux reference uses
private mount/cgroup namespaces. `python3 cgroup/diagnose_vm.py` requires the
running VM to match the compiled source audit and fixture hashes before testing.

A successful fixture qualifies its exercised hierarchy contracts only. Full
systemd unit boot and enforcement require separate tests and remain false until
recorded otherwise.
