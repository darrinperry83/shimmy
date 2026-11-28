# Linux capabilities over XNU credentials

The supported capability mask covers CHOWN, SETUID, SETGID, SETPCAP,
NET_BIND_SERVICE and NET_RAW. Linux effective, permitted, inheritable,
ambient and bounding state participates in XNU credential identity.
Native fork retains the immutable credential. Linux UID transitions and
exec derive a new one. Dropping permitted or inheritable bits lowers the
corresponding ambient bits. A regular nonroot Linux exec receives the
ambient set as permitted and effective.

Native Internet socket checks apply NET_BIND_SERVICE to privileged port
binds and NET_RAW to the supported ICMP and ICMPv6 raw sockets. The ordinary
native socket checks and MAC policies still run. The capset and ambient
mutation paths require a single native thread because the credential is
process-wide. File capabilities and the remaining securebits flags are
pending.

The existing verifier exercises the empty ambient set, ABI versions, identity
transitions, and ownership checks. The resolver fixture checks the
KEEP_CAPS securebit, the UID drop, ambient propagation through exec, and
socket authority before and after a capability drop.

```sh
python3 experiments/xnu-linux-abi/ambient/verify.py --linux-reference
python3 experiments/xnu-linux-abi/ambient/diagnose_vm.py
python3 experiments/xnu-linux-abi/ambient/verify_resolver.py
python3 experiments/xnu-linux-abi/ambient/verify_resolver.py --vm
```

## Earlier empty-set checkpoint

This is the narrow contract required when original systemd restores the empty
ambient set before spawning an executor. The personality has no grantable Linux
ambient or inheritable capability state. PR_CAP_AMBIENT queries report absence,
lowering/clearing an already-empty set succeeds, and raises fail EPERM. Invalid
operations, capability numbers above the pinned 0–40 namespace, and nonzero
reserved arguments fail EINVAL.

The versioned `capget` and `capset` headers support Linux v1, v2, and v3.
The supported native root view exposes `CAP_CHOWN`, `CAP_SETUID`,
`CAP_SETGID`, and `CAP_SETPCAP`. The mutable transition accepts effective and permitted
subsets of the two set-ID capabilities. Linux PID lookups reuse the owned
domain's PID view.

The transition uses flags in XNU's immutable POSIX credential. While a
restricted credential still carries a real, effective, or saved UID of 0,
the Linux syscall entry admits capability queries, identity operations,
and exit. Other operations, including fork, exec, and file ownership
changes, fail with `EPERM`. Native VFS ownership authorization also
rejects the restricted credential. This profile is limited to single-threaded
callers. The parent's credential stays independent.

`PR_SET_KEEPCAPS` can preserve the permitted set across the final UID
change. The effective set drops to zero, and the now-unprivileged task
can clear the retained set. Activating retained set-ID capabilities as a
non-root process is unsupported. Exec clears the transition flags. Bounding
sets inherit across fork. While running with the native root authority,
`PR_CAPBSET_DROP` removes capabilities from the bounding set without
changing current effective or permitted capabilities. The next Linux ELF
exec snapshots the retained supported bits in the XNU credential. If
`CAP_CHOWN`, `CAP_SETUID`, or `CAP_SETGID` was removed, XNU disables its
generic superuser override while preserving POSIX IDs. The retained
capabilities authorize specific native checks. In the CHOWN-only profile,
numeric ownership changes work while file access still uses native POSIX and
ACL checks, and arbitrary UID/GID changes fail. Exec with only
`CAP_SETPCAP` removed preserves the normal native identity and ownership
paths used by journald, and further bounding-set changes fail. File
capabilities and audit authority remain unsupported.

```
python3 experiments/xnu-linux-abi/ambient/verify.py --linux-reference
python3 experiments/xnu-linux-abi/ambient/diagnose_vm.py
```

The same raw ELF runs with root and native UID/GID 65534, checks all 41 valid
ambient queries/lower operations, denied raises, idempotent clearing, malformed
arguments and unchanged real/effective IDs. It also checks version negotiation,
legacy output size, invalid pointers, and empty-set behavior. A separate
native-only ELF also checks that the restricted child cannot open a file or
fork during the UID-0 portion of the credential transition. The shared ELF
checks denied file ownership changes, UID/GID and group updates, permitted
retention across the UID change, the final capability drop and denied UID-0
restoration. The parent can still change the same file's ownership. Runtime
qualification requires the matching live kernel, source audit and fixture
hashes. Full capability and init ABI flags remain false.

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
