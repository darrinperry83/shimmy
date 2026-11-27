# Linux SVC selection

Linux AArch64 selects its syscall in x8. x16 is scratch state and must not select
XNU's platform syscall before the Linux process personality is checked.

The original entry order diverts clock_gettime with x16=0x80000000 (also its
sign-extended form) into platform_syscall. Unknown platform operations return
without changing x0, so clock ID 1 becomes a positive syscall result and glibc
stores the invalid errno -1. The platform handler returns directly through
thread_exception_return; the panic after its call is unreachable on this path.

The isolated build now dispatches the Linux personality first. The dispatcher
refreshes cached credentials after validating personality/state/SVC immediate.
Unmatched native calls retain the original credential-update/platform ordering.
The source audit also checks sleh, which is built outside the feature overlay map.

Run `python3 entry/verify.py` from this directory's parent to build the same
clock probe against pinned Arch glibc and verify it on Linux. After installing
the candidate and mounting the recorded APFS root, run
`python3 entry/diagnose_vm.py`. It checks root and UID 65534, both colliding x16
forms, ordinary scratch values, the untouched Darwin platform path, and native
domain cleanup. It does not qualify full init boot.
