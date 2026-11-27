# Executor diagnostic

This uses the actual glibc posix_spawn implementation and a child returning 37.
It is not a successful spawn qualification yet. The Linux reference succeeds;
the current XNU implementation returns EOPNOTSUPP. The syscall ring identified mmap as the first failure. After the stack fix, it
reaches clone3 and then clone. Accepting MAP_STACK is only the first prerequisite;
CLONE_VM and CLONE_VFORK are still missing.

The probe is built against the pinned reference image. The native supervisor is
VM-only and runs inside the verified APFS root. No driver or userspace changes
are inferred from a successful diagnostic.

Reference: [glibc's Linux spawn implementation](https://sourceware.org/git/?p=glibc.git;a=blob;f=sysdeps/unix/sysv/linux/spawni.c).
