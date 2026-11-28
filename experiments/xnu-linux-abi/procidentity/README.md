# Boot and random UUID contract

`verify.py` builds one freestanding AArch64 ELF and runs it on the pinned Linux
reference. The fixture checks boot-ID stability across reads, fork and procfs
remounts, fresh v4 UUIDs, EOF/seek/partial-read behavior, failed-copyout offsets,
directory traversal/enumeration and read-only root/nonroot access. Its native
supervisor reuses the isolated cgroup fixture runner and never mounts over the
host or installed Arch root.

`diagnose_vm.py` requires an audited matching live candidate, verifies source
and artifact hashes, runs two independent domains and compares both reported
boot IDs with native `kern.bootsessionuuid`. It also requires all nine native
resource counts to settle at zero. Linux-only preparation does not promote the
native runtime gate.

The pending runtime backend is in `mounts/runtime.inc`: the new procfs tree
uses native boot-session identity and XNU's CSPRNG. Its compiled candidate is
not yet boot-qualified. The complete service prerequisite packet is tracked in
[service_boot](../service_boot/README.md), so later service requirements are
prepared together before another promotion attempt.

```
python3 experiments/xnu-linux-abi/procidentity/verify.py
# Only after installing and verifying a matching candidate:
python3 experiments/xnu-linux-abi/procidentity/diagnose_vm.py
```
