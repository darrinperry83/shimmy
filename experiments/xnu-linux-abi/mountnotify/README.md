# Mount-unit preparation

This batch isolates what original systemd needs to learn about actual mount
changes. It supplements the original glibc service-boot fixture with a shared,
freestanding AArch64 Linux ELF that runs unchanged on Linux and the XNU
personality. The native supervisor supplies a private, owned domain and chroot;
it does not claim to implement Linux mount namespaces.

Run from the repository root:

```sh
python3 experiments/xnu-linux-abi/mountnotify/prepare.py --native-baseline
```

The VM frontend must be stopped and the installer root idle for native tests.
Without `--native-baseline`, preparation builds and runs only the Linux
references. Each run archives the exact ELFs, supervisors, manifests, logs and
hashes beneath `out/mountnotify-preparation/<timestamp>/`. A Linux failure,
timeout, missing structured native result, artifact mismatch or nonzero final
resource count aborts preparation. A native assertion failure is retained as a
failure, never promoted to native support. Checked-in historical evidence is
not overwritten automatically.

## Prepared contracts

The matrix crosses legacy `mount` and descriptor-based
`fsopen/fsconfig/fsmount/move_mount` with three observation modes:

| Mode | Required behavior |
| --- | --- |
| Visibility only | Child mounts a real tmpfs and exits after closing its mount descriptions. Parent reads the mounted filesystem through a previously opened `mountinfo` fd. A duplicate description can read the same report. Read-only remount changes reported flags and actually rejects file creation with EROFS. Unmount removes the entry. |
| `ppoll(POLLPRI)` | Initially quiet, reports POLLPRI and POLLERR after publication, remount and unmount. A second poll without another change is quiet. Reading an updated snapshot before polling must not acknowledge the notification. |
| `epoll(EPOLLPRI)` | Registration succeeds, returns the checked user token and PRI/ERR for each real topology change, then becomes quiet. The same real filesystem and read-only enforcement checks apply. |

Polling acknowledgment is deliberate. Linux v6.8
[`mounts_poll`](https://github.com/torvalds/linux/blob/v6.8/fs/proc_namespace.c)
updates `seq_file.poll_event` when it observes a new namespace event. It does
not maintain persistent priority readiness until the mount report is read.
The first expanded reference test rejected that mistaken assumption; its log
is preserved in `out/mountnotify-preparation/1795836916034234000/`.

## Native implementation batch

Keep actual mount placement, flags, authorization, busy references and teardown
with XNU VFS. The current native visibility tests must stay passing. Add an
observer for owned proc mount-report open descriptions, retaining native vnode
identity and fileglob lifetime. Duplicated fds share observation state;
independent opens need independent state. Descriptor close and forced procfs
unmount must not leave callbacks referring to reclaimed filesystem nodes.

Publish a domain-scoped generation only after an actual visible mount or
successful remount, and when an owned visible mount is removed. Detached mount
creation is not visible publication; attachment is. Failed operations and
another domain's changes must not notify this view. Use native knote wakeups
and explicit acknowledgment at the Linux poll/epoll observation boundary.
Speculative kqueue readiness checks must not consume an event before delivery.
Do not reuse the socket observer's repeated-level predicate for this contract.

The poll mask and native filter registration currently reject POLLPRI for this
descriptor. The epoll backend currently rejects vnode targets. Extend those
paths specifically for owned mount-report descriptions; ordinary regular files
must retain their existing behavior. Preserve ppoll signal-mask restoration,
fd-close ownership, and the existing socket, pipe and one-shot regressions.

Before promotion, add independent-open/dup observation, coalesced changes,
failed-operation silence, cross-domain silence, read fault/seek behavior and
close/unmount lifetime tests. Account for owned mount records and live report
observers so a surviving tmpfs cannot disappear from cleanup checks merely
because its creating process exited. Then require the original `tmp.mount`
state transition and both full regression matrices, with the 31A69145 rollback
collection preserved. Neither this preparation nor a passing raw fixture alone
establishes full init, external D-Bus, networking, installation or hardware boot.

The actual original-systemctl failure properties are recorded separately in
[`unit-failures-31a.json`](../service_boot/unit-failures-31a.json). Mount
notification is the next coherent batch; OOM adjustment, runtime-directory
setup, limits, I/O priority, static executable loading, filesystem watches,
FIFO/seqpacket activation and networking remain separate requirements.
