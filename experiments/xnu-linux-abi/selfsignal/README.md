# Current-thread signals

This adds `tgkill(getpid(), gettid(), signal)` for the existing single-thread
Linux process contract. XNU's `psignal_uthread` owns the target thread, pending
bits, masks, ignored/caught/default actions, AST delivery and process termination.
No secondary scheduler or signal-delivery thread is introduced.

Linux `SI_TKILL` metadata is recorded at native pending-bit publication, preserves
standard-signal coalescing, and is consumed by signalfd or the caught Linux signal
frame. The caught frame also carries the sender PID/UID for ordinary mapped
asynchronous signals. Darwin's native signal frames and metadata are unchanged.

The same raw ELF runs on Linux and XNU with root and UID/GID 65534. It checks
signal-zero validation, malformed IDs/signals, blocked self-signals and coalescing,
rt_sigpending, signalfd metadata, caught-handler metadata, ignore behavior, and a
forked child's real default SIGABRT termination. A native-only fixture checks
explicit unsupported boundaries.

```
python3 experiments/xnu-linux-abi/selfsignal/verify.py --linux-reference
python3 experiments/xnu-linux-abi/selfsignal/diagnose_vm.py
```

Other positive TGID/TID pairs, multiple native threads, unmapped Linux signals
and domain-init default actions remain explicitly unsupported. This does not
implement general Linux threads or full tgkill/tkill semantics. It does not fix
the reason an application chooses to call abort. Kernel/runtime qualification is
reported separately from the Linux reference result.

The matching VM checkpoint passes these tests and the earlier regressions. Run
`python3 experiments/xnu-linux-abi/qualify_vm.py STAGE` for the retained batch.
The command waits for startup completion, checks live identity/source, and keeps
logs in `out/qualification`. A passing batch does not mean systemd finished
booting. The manager diagnostic remains bounded and unsupported gaps remain.
