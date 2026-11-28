# Linux threads on VMAPPLE

Legacy AArch64 `clone` creates a native XNU thread in the calling task when
the request shares the address space, filesystem context, file table, and
signal dispositions. The child starts at the caller's post-syscall PC with
its own stack, Linux TLS and signal mask. Worker TIDs derive from native
thread IDs in a range above Darwin process IDs. `getpid` retains the
process's Linux-visible ID.

The thread exit path clears the registered TID word and wakes a matching
futex waiter. The native task tears down and reaps the process when its
last thread exits. The reactor uses the native VM map identity for
private futexes and native backing object identity and offset for
shared keys. `WAIT_BITSET` supports absolute monotonic or realtime
deadlines.

Run `python3 threads/verify.py` for the AArch64 Linux fixture and
`python3 threads/verify.py --vm` on the booted VMAPPLE candidate with the
Arch volume mounted and idle. The probe checks separate TLS and TIDs,
a timed join, successful joins, and the process wait status after its
leader and final worker exit. Both commands test root and UID 65534.
The VM qualification suite consumes the same built fixture.

Further thread ABI work includes `clone3`, sibling-directed signals,
robust mutex teardown, and process-shared futex qualification.
