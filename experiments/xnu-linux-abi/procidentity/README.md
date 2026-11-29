# Proc boot, random and hostname identity

`verify.py` builds one freestanding AArch64 ELF and runs it on the pinned Linux
reference. The fixture checks boot-ID stability across reads, fork and procfs
remounts, fresh v4 UUIDs, EOF/seek/partial-read behavior, failed-copyout offsets,
directory traversal/enumeration and read-only root/nonroot access. It also
compares `uname` with `/proc/sys/kernel/hostname` and checks the `EPOLLERR`
notification that journald receives after `sethostname` with an empty interest
mask. The Linux reference runs in a private UTS namespace. Its native
supervisor reuses the isolated cgroup fixture runner and never mounts over the
host or installed Arch root.

The UTS cases cover hostname and NIS domain-name isolation, namespace creation
through both `unshare` and `clone`, inheritance across fork, joining through
a retained descriptor, and denial after dropping privileges. The procfs UTS
entry is a native vnode handle with the namespace's inode number. Linux-style
magic-link text and nsfs ioctls are separate ABI work.

`diagnose_vm.py` requires an audited matching live candidate, verifies source
and artifact hashes, runs two independent domains and compares both reported
boot IDs with native `kern.bootsessionuuid`. It verifies that the Darwin
hostname stays unchanged and that native resource counts, including proc
observers and UTS namespaces, settle at zero. Linux-only preparation does not promote the
native runtime gate.

The runtime backend in `mounts/runtime.inc` uses native boot-session identity
and XNU's CSPRNG. A72E176D passes this same ELF in two independent domains;
both IDs match `kern.bootsessionuuid`, including remounts and UID 65534 reads.
Static proc directories retain weak native vnode identities while inactive,
so parent traversal survives after credentials change. Reclamation clears the
weak cache, and unmount does not retain a use reference. This fixture is also
included in the candidate's passing 35-group experimental regression run. The complete service prerequisite packet is tracked in
[service_boot](../service_boot/README.md), so later service requirements are
prepared together before another promotion attempt.

```
python3 experiments/xnu-linux-abi/procidentity/verify.py
# Only after installing and verifying a matching candidate:
python3 experiments/xnu-linux-abi/procidentity/diagnose_vm.py
```
