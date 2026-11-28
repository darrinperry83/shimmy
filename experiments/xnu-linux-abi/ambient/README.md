# Empty ambient capability set

This is the narrow contract required when original systemd restores the empty
ambient set before spawning an executor. The personality has no grantable Linux
ambient or inheritable capability state. PR_CAP_AMBIENT queries report absence,
lowering/clearing an already-empty set succeeds, and raises fail EPERM. Invalid
operations, capability numbers above the pinned 0–40 namespace, and nonzero
reserved arguments fail EINVAL.

There is no per-process capability cache to diverge from native credentials and
no native credential mutation in this handler. This does not implement capget,
capset, bounding-set changes, file capabilities or capability-based
privilege separation. Those APIs remain unsupported. In particular, an empty
ambient set does not mean a native root process has dropped its privileges.

The immutable native default policy is now queryable: `PR_GET_SECUREBITS` and
`PR_GET_KEEPCAPS` return zero. Setting securebits to the same zero policy requires
native root authority; clearing already-clear keepcaps is idempotent. Nonzero
policy changes return `EOPNOTSUPP`. This avoids systemd attempting to change a
policy already in effect, without claiming capability grants, retention or
unenforced privilege drops. Fork/exec and unprivileged queries are covered by
the service identity fixture.

```
python3 experiments/xnu-linux-abi/ambient/verify.py --linux-reference
python3 experiments/xnu-linux-abi/ambient/diagnose_vm.py
```

The same raw ELF runs with root and native UID/GID 65534, checks all 41 valid
ambient queries/lower operations, denied raises, idempotent clearing, malformed
arguments and unchanged real/effective IDs. A separate native-only ELF ensures
unimplemented effective/permitted/bounding APIs remain unsupported. Runtime
qualification requires the matching live kernel, source audit and fixture hashes;
full capability and init ABI flags remain false.

Checkpoint `C7AD4219-AA31-38A4-AB90-CF51F5C3303D` passes the narrow contract.
Original Arch systemd advances beyond ambient restoration to executor spawning,
which fails EOPNOTSUPP. The first bounded manager attempt terminated with SIGTRAP;
subsequent attempts reached the ordinary timeout. The failure and native crash
report are retained in the checkpoint archive. This does not qualify stable init
boot. See [evidence.json](evidence.json) for the individual results and hashes.
