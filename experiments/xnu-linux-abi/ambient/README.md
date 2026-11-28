# Linux capability queries and empty ambient set

This is the narrow contract required when original systemd restores the empty
ambient set before spawning an executor. The personality has no grantable Linux
ambient or inheritable capability state. PR_CAP_AMBIENT queries report absence,
lowering/clearing an already-empty set succeeds, and raises fail EPERM. Invalid
operations, capability numbers above the pinned 0–40 namespace, and nonzero
reserved arguments fail EINVAL.

The versioned `capget` and `capset` headers support Linux v1, v2, and v3.
A task whose native real, effective, and saved UIDs are all nonzero has
empty effective, permitted, and inheritable sets. It can query that state
and reapply it, and valid-bit privilege grants return `EPERM`. A task with
any root UID returns `EOPNOTSUPP` for capability data reads and changes.
Version negotiation still works for that task. Linux PID lookups use the
owned domain's existing PID view. Native credentials remain authoritative.
Bounding-set changes, file capabilities, and root capability enforcement
are pending.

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
arguments and unchanged real/effective IDs. It also checks version negotiation,
legacy output size, invalid pointers, and empty-set behavior. A separate
native-only ELF checks the unsupported root operations, including after a
temporary effective UID drop that leaves a saved UID of 0. Dropping the saved
UID as well makes the empty capability query available. Runtime qualification
requires the matching live kernel, source audit and fixture hashes. Full
capability and init ABI flags remain false.

Candidate 700C5DB1 passed these capability checks and all 49 VM
qualification groups, including original systemd getty/login and TTY
job control. Reports are under `out/qualification/1795852473913338000`
and `out/checkpoints/700c5db1-be80-33e0-915b-5717f422c7a7`.

Checkpoint `C7AD4219-AA31-38A4-AB90-CF51F5C3303D` passes the narrow contract.
Original Arch systemd advances beyond ambient restoration to executor spawning,
which fails EOPNOTSUPP. The first bounded manager attempt terminated with SIGTRAP;
subsequent attempts reached the ordinary timeout. The failure and native crash
report are retained in the checkpoint archive. This does not qualify stable init
boot. See [evidence.json](evidence.json) for the individual results and hashes.
