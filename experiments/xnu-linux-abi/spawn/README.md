# Original glibc spawn on XNU

The pinned Arch glibc `posix_spawn` implementation passes on VM kernel
`A680AF15-E53F-3212-9898-4FD0147C932C` with the experimental
`kern.rdxnu_linux_vfork=1` switch. The default remains disabled pending broader
shared-map ownership qualification. This is not a full systemd boot claim.

The identical fixture runs on Linux and XNU. It launches a child returning 37
by pathname, with a filled signal-mask spawn attribute, and through an
`O_PATH|O_CLOEXEC` descriptor pinned at `/proc/self/fd/<n>`. All three must spawn
and reap the expected status. The native supervisor runs within the verified
case-sensitive APFS root. The fixture mounts proc only when absent and removes
its own mount afterward.

Native exec uses an unpublished shadow proc with the same stable process
identity. Proc-fd access accepts that identity and resolves the still-executing
caller's file table, because XNU's shadow table has already excluded CLOEXEC
entries. The held vnode still undergoes normal native executable permissions.
The terminal component is retained for native process naming. Clearing it had
produced an empty name, which matched XNU DEVELOPMENT's default error-exit panic
filter when the child exited 37. Failed-candidate panic reports are archived.

Run `spawn/verify.py`, temporarily enable the experimental switch in the test
VM, then run `spawn/diagnose_vm.py`. The diagnostic verifies the live kernel and
compiled sources, checks fixture hashes, preserves raw output (including a
timeout), and exits nonzero on failure. Restore the switch after testing.

Original systemd now advances past pinned executable lookup and reports
`Function not implemented` from PID-reference creation. PIDfds remain a
separate missing contract; spawn success does not qualify them or full init.
