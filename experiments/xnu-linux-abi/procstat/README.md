# Native process identity for Linux procfs

`/proc/<pid>/stat` is formatted on read from the referenced XNU process and task.
The existing procfs domain and unique-process-ID checks apply to lookup and each
read, so an old open file cannot attach to a new process that reuses the PID.
No host-side text files or process cache supplies these values.

The implementation exports the 52-field layout, including native process/parent,
process-group/session identity, command, state, nice, thread count, process start,
CPU time, virtual size, resident pages and RSS resource limit. Mach CPU and start
timestamps are converted to Linux USER_HZ=100. Native exec preserves ps_start.
Reaped-child usage comes from native p_cru. Native pageins approximate major
faults; other native faults approximate minor faults. These counters do not claim
identical Linux fault classification. Start time currently uses XNU absolute
uptime; suspend-inclusive Linux boot-time qualification remains outstanding.

Controlling terminals are translated through the domain's native device mounts;
native device IDs are never exposed as Linux IDs. A terminal without a Linux
namespace device mapping is reported as unmapped. Address, signal bitmap,
tracing, scheduler CPU and block-I/O fields are not exported and remain zero.
Only normal Linux scheduling is currently supported. Zombie procfs lookup is
not implemented yet; this change covers live/stopped processes and disappearance
after reaping, and does not claim complete procfs compatibility.

`verify.py` builds an original glibc Linux ELF and runs it as root and UID 65534
on the pinned Linux reference image. The fixture checks all 52 fields parse,
parent/group/session identity, parentheses in comm, advancing native CPU time,
stopped child state, fork/exec start-time stability and invalidation of an open
stat descriptor after child reaping. `diagnose_vm.py` runs the same fixture in
separate guarded XNU domains as root and UID 65534, then checks object cleanup.
An original systemd boot attempt is a separate qualification case: fixture
success alone does not prove getty, full init, networking or installation.

The boot-attributes check covers `SigBlk`, `SigCgt` and `SigIgn` in
`/proc/PID/status`. They report the leader's mask and native signal dispositions.
The same fixture reads the native descriptor, PID and thread ceilings under
`/proc/sys` and checks that `cap_last_cap` agrees with the Linux capability API.
The global host limits are read-only from Linux domains.

The comparison fixture also caught an existing PR_SET_NAME discrepancy: the
Linux syscall updated XNU's thread label but left the process comm unchanged.
For the currently supported single-thread Linux process model, it now updates
both under the native process lock. The native proc snapshot takes that lock
when reading comm. This is not a claim of multi-thread Linux comm semantics.

Run the complete suite in both supported qualification modes:

```
python3 qualify_vm.py STAGED_NAME
python3 qualify_vm.py STAGED_NAME --enable-vfork
```

The second mode first checks the shared-map spawn fixture, then exercises the
same contracts with the experimental spawn gate enabled. The runner restores
the previous gate in a finally block and records restoration in the report.
The default mode deliberately leaves the gate unchanged. systemd's bounded
manager attempt reports cleanup separately from boot success: reaching a target
while services fail is not a successful init boot.
