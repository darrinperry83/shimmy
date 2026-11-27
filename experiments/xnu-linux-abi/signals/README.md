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

The native XNU runtime gate passes on kernel
`71C9DDFC-F6F3-3E65-A1B8-27C01FE57DD4`; see [evidence.json](evidence.json).
The extended fixture covers alternate stacks, a fatal malformed return frame,
interrupted reads with and without SA_RESTART, and rt_sigsuspend mask restoration.
Original Arch Bash also passes scripted PTY foreground/background job control.

```sh
python3 experiments/xnu-linux-abi/signals/diagnose_vm.py
python3 experiments/xnu-linux-abi/installer/diagnose_vm_tty.py --job-control
```

Synchronous fault payloads, SIGCHLD metadata, real-time signals, SS_AUTODISARM,
SVE/SME contexts and complete signal/job-control qualification remain incomplete.
Physical keyboard modifiers have not been tested. Original systemd currently
fails manager allocation with unsupported signal-mask/signalfd requirements;
a passing terminal fixture does not qualify full systemd boot.

ABI references: [Linux sigcontext](https://github.com/torvalds/linux/blob/master/arch/arm64/include/uapi/asm/sigcontext.h),
[Linux ucontext](https://github.com/torvalds/linux/blob/master/arch/arm64/include/uapi/asm/ucontext.h),
[Linux signal implementation](https://github.com/torvalds/linux/blob/master/arch/arm64/kernel/signal.c).

The full-mask fixture also checks Linux's 64-bit blocked mask across ordinary
and nested handlers, `sigaction` handler masks, `rt_sigreturn`, `rt_sigsuspend`,
fork and ELF exec. XNU continues to own delivery for mapped native signals;
the personality preserves the additional blocked bits in its owned thread tail.
Preserving those bits does not qualify real-time signal generation or queues.
