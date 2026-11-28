# AArch64 Linux syscall filtering

An Arch thread can install a classic seccomp BPF program after setting
`PR_SET_NO_NEW_PRIVS` or by holding effective `CAP_SYS_ADMIN` in its owned
Linux domain. The capability is bound to the originating domain and applies
to the Linux filter install path. XNU validates the program before attaching it and
evaluates it before dispatching Linux syscalls. Filters are inherited across
fork, exec and native pthread creation. The supported actions are
`ALLOW`, `LOG`, `ERRNO`, `KILL_THREAD` and `KILL_PROCESS`. The LOG flag
requests logging of denied calls, and the LOG action records a call before
allowing it to proceed. XNU writes these events to its rate-limited kernel
log. The TSYNC flag is supported for a single-threaded process. Unsupported
flags and actions fail explicitly.

The personality syscall supports the native `PER_LINUX` execution domain and
the Linux query sentinel. Requests for other execution domains or flags fail.

Run the AArch64 Linux reference and then run the identical ELF against the
staged VMAPPLE kernel with its Arch volume mounted and console stopped.

```sh
python3 seccomp/verify.py
python3 seccomp/verify.py --vm
```

Both runs exercise root and UID 65534. The VM report binds the results to the
running kernel UUID and source audit and checks that all filter objects are
released after the test.
