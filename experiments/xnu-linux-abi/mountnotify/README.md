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

The 31A69145 preparation baseline rejects POLLPRI and vnode epoll targets.
The 75FEC966 implementation extends these paths specifically for owned
mount-report descriptions. Ordinary regular files retain their rejection;
ppoll signal-mask restoration and the existing socket/pipe regressions pass.

The expanded raw fixture now covers independent opens, duplicate observation,
coalesced remounts and silence after a failed unmount. Cross-domain silence,
read fault/seek details, nested queues, edge-triggered behavior and forced
procfs-unmount observer lifetime remain additional gates. The original
`tmp.mount` transition is still required. Neither a passing raw fixture nor the
bounded manager diagnostic establishes full init, external D-Bus, networking,
installation or hardware boot.

The actual original-systemctl failure properties are recorded separately in
[`unit-failures-31a.json`](../service_boot/unit-failures-31a.json). Mount
notification is the next coherent batch; OOM adjustment, runtime-directory
setup, limits, I/O priority, static executable loading, filesystem watches,
FIFO/seqpacket activation and networking remain separate requirements.

## Native observer checkpoint and retained integration failure

75FEC966 passes 41 default and 43 experimental qualification groups, including
all six unchanged Linux/XNU raw mount ELFs and original getty/login shell
restart. All twelve cleanup counts return to zero. Native fileglob sidecars
retain vnode I/O and offsets; a domain-scoped observer list supplies native
knote wakeups. Speculative readiness checks do not acknowledge changes. Poll
delivery acknowledges its generation, and epoll acknowledges only selected
events after successful output copy. Mount records and open observers retain
their native domain ownership and have separate live counters.

The first experimental run failed cleanup even though both login shells ran:
seven real tmpfs layers remained on `/tmp`, retaining two domains. The existing
supervisors unmounted only one layer per path. Their bounded cleanup now
rechecks the actual filesystem boundary and removes each known layer. A
UUID-pinned VM-only administrative tool removed the original orphans; native
mount, observer and domain counters then reached zero. The failed run and its
mount list are preserved alongside the passing rerun, not overwritten.

Original systemd still reports `tmp.mount` protocol failure because its
libmount monitor fails initialization. The raw priority fixture does not cover
this library's complete contract. `libmount_probe.c` now exercises the original
library in kernel-only, nested epoll and combined kernel/userspace modes:

```sh
python3 experiments/xnu-linux-abi/mountnotify/prepare_libmount.py
python3 experiments/xnu-linux-abi/mountnotify/diagnose_libmount_vm.py
```

All three Linux modes pass. On 75FEC966 all three fail at
`mnt_monitor_get_fd()` with -95, with all twelve counters zero after each run.
The libmount SHA256 matches the installed Arch root:
`216b374833f0653c5ba4d7d339de7e3e591cd6f429445b7d68ec320846fd469d`.
The prepared dependency root is separate from the installer root.

The original [mountinfo monitor source](https://github.com/util-linux/util-linux/blob/v2.42.4/libmount/src/monitor_mountinfo.c)
registers EPOLLIN with EPOLLET and drains the initial event. Our current mount
interest mask rejects EPOLLET. The complete continuation must also cover
nesting this monitor's epoll in sd-event and the real
[/run/mount filesystem-watch path](https://github.com/util-linux/util-linux/blob/v2.42.4/libmount/src/monitor_utab.c).
The later stages have not yet been reached by the native original-library
fixture. Do not enable ignored flags, return a permanently readable queue or
silently accept unsupported watches to advance it.

[`evidence.json`](evidence.json) binds the candidate, passing matrices, retained
failure and original-library baseline. Original `tmp.mount`, full init and
installer gates remain false. 31A69145 and FED604C5 rollback collections remain
preserved.
