# Service resource limits and supplementary groups

Linux `prlimit64`/`setrlimit` now accept `RLIMIT_MEMLOCK` through XNU's native
`dosetrlimit`. That updates both the native process limit and its Mach VM user
wiring limit. Native privilege checks and limit inheritance remain in charge.
For an experimental shared-map spawn child, its process limit is updated while
the parent's borrowed map quota is left intact. XNU's exec path installs the
child's limit on its fresh map. Memory-locking operations in a borrowed map
remain unimplemented.
This batch does not implement Linux memory-locking syscalls or qualify their
page-accounting and error semantics.

Linux `getgroups`/`setgroups` use XNU credential updates and authorization. Darwin
stores the effective gid in the first native group slot, so Linux supplementary
groups are separately retained for the ABI view, copied on fork and preserved
across Linux exec. An explicit empty supplementary list still leaves Darwin's
effective-gid slot intact. Explicit Linux lists are sorted, including duplicates.
Memberd resolution is disabled when setting an explicit group list.

The native group array bounds this implementation: at most `NGROUPS - 1`
supplementary entries can be set. Larger otherwise-valid Linux lists return
`EOPNOTSUPP`; they must not be accepted without native authorization coverage.
The Linux-valid gid colliding with Darwin's `KAUTH_GID_NONE` sentinel also returns
`EOPNOTSUPP`. Linux's invalid all-ones gid returns `EINVAL` without changing groups.
Full Linux capabilities, thread credentials and UID/GID-changing syscalls are
separate work. The current supported Linux task model has one native thread.

The shared glibc-linked fixture tests memory-limit validation, readback, fork/exec
inheritance, unprivileged hard-limit denial, group-list size queries, empty and
duplicate lists, pointer errors, fork isolation and exec preservation. The native
supervisor pauses the fixture and inspects its actual Darwin credential array
before acknowledging it, so a Linux-only cached list cannot produce a pass.

Candidate `CD7AD273-882C-3A6D-90F5-087A6223AE4A` passes the same fixture as root
and UID 65534 on XNU, with native credentials observed by the supervisor. With
experimental shared-map spawn enabled, separate child exit and exec tests verify
private resource-limit values and unchanged parent limits. The default-disabled
configuration also passes the ordinary fork/exec and credential tests.

All 21 qualification groups pass with zero final cleanup counts. Exact fixtures,
logs and source audit are bound in [evidence.json](evidence.json). The original
systemd no longer reports the `RLIMIT_MEMLOCK` or supplementary-group discovery
failures. It next reports capability setup, credential mounts, runtime-directory
setup and OOM adjustment requirements. Its multi-user target message is observed,
but getty repeatedly exits/restarts: no working systemd login or full init boot
is claimed. Complete Linux credentials, capability enforcement and memory-wiring
syscalls remain unqualified.
