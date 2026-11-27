# Linux signal delivery on native XNU threads

Native XNU continues to own pending signals, permission checks, selection of the
target thread and disposition processing. The personality boundary constructs
an AArch64 Linux frame and restores it on Linux `rt_sigreturn` (139). The frame
has Linux siginfo/ucontext/sigcontext layout and an FPSIMD record. It does not
advertise SVE or SME state. Native Darwin signal delivery retains its old path.

```sh
python3 experiments/xnu-linux-abi/signals/verify.py --linux-reference
```

The static ELF checks nested asynchronous handlers, a blocked pending signal,
mask restoration, integer/SIMD registers, and return with/without SA_RESTORER.
Its reference passes on ARM64 Linux. An RX trampoline in the native process map
provides the return entry when no application restorer is supplied; the page is
written before execute protection is enabled and is never intentionally RWX.

**The XNU runtime gate remains unproven until the candidate is booted and the same
ELF passes there.** Alternate-stack setup/restoration, synchronous fault payloads,
SIGCHLD metadata, real-time signals, interruption/restart semantics, malformed
frames and complete terminal job control require additional qualification.
Building this implementation is not evidence that these contracts work.

ABI references: [Linux sigcontext](https://github.com/torvalds/linux/blob/master/arch/arm64/include/uapi/asm/sigcontext.h),
[Linux ucontext](https://github.com/torvalds/linux/blob/master/arch/arm64/include/uapi/asm/ucontext.h),
[Linux signal implementation](https://github.com/torvalds/linux/blob/master/arch/arm64/kernel/signal.c).
