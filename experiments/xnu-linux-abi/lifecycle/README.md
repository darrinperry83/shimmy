# Parent-death lifecycle

Linux `PR_SET_PDEATHSIG` / `PR_GET_PDEATHSIG` use a private personality sidecar,
with native XNU parent references, unique process identities, exit/reparent hooks
and native signal posting. No polling process or second process tree is used.
Fork starts with an empty setting; committed ordinary exec transfers the setting.
Native effective-credential changes clear it. Only signals with a native mapping
are accepted; other valid Linux signals return `EOPNOTSUPP` without changing state.

The raw AArch64 fixture runs unchanged on Linux and XNU. It synchronizes parent
exit with pipes and checks fork clearing, blocked pending/signalfd metadata,
ordinary exec, explicit cancellation, subreaper adoption and default SIGKILL.
The native constraints fixture additionally checks unsupported signal handling
and rejection of `CLONE_NEWNS` with `EINVAL`. Mount namespaces remain unsupported.
Unchanged systemd recognizes that errno and can run generators without its mount
namespace sandbox.

```
python3 experiments/xnu-linux-abi/lifecycle/verify.py --linux-reference
python3 experiments/xnu-linux-abi/lifecycle/diagnose_vm.py
```

`rt_sigpending` reports the calling thread's blocked native and queued Linux
signals. Size 0–8 is accepted; larger buffers and invalid pointers are checked.
The same ELF exercises a standard blocked signal and virtual signals 16 and 64,
including non-destructive short queries and signalfd consumption.

The runtime gate requires an exact live kernel UUID, matching compiled source
and unchanged fixture hashes. Parent-thread death, repeated adopter death,
credential transitions and caught-handler delivery need dedicated qualification;
these tests do not establish the full process, namespace or init ABI.
