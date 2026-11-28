# Prepared service-boot integration batch

The acceptance target is original Arch systemd and its installer unit graph,
with journal, D-Bus, login, networking and install/recovery working on XNU.
FED604C5 is the preserved console/transport checkpoint. A listening socket or
a successful reference fixture does not establish a running service.

## Inputs prepared before another candidate boot

`audit_units.py` reads the verified case-sensitive APFS root and records every
installed unit/drop-in directive, dependency symlink and file digest in
`unit-catalog.json`. The original root archive digest and volume UUID bind that
inventory to the installer root. This is a catalogue, not a replacement for
systemd's dependency resolver or proof that runtime generators have run.

`prepare.py` builds and executes the contracts below on the pinned Linux image.
It preserves the actual ELF files, source/ELF/log hashes and pass markers under
`out/service-boot/`. XNU must execute those same artifacts with an owned initial
domain root. The mount fixture's namespace/root setup belongs to the platform
runner: Linux uses a private mount namespace; XNU must supply its isolated,
owned root. The fixture does not pretend that Linux unshare is implemented.

```
python3 experiments/xnu-linux-abi/service_boot/audit_units.py
python3 experiments/xnu-linux-abi/procidentity/verify.py
python3 experiments/xnu-linux-abi/service_boot/prepare.py
```

## Grouped implementation and acceptance

| Group | Required behavior and prepared evidence | Native implementation boundary |
| --- | --- | --- |
| Boot identity and private temporary-directory preparation | Stable boot ID across reads, fork, mounts and domains; fresh v4 UUIDs; read-only access for root/nonroot. Original systemd's `setup_tmp_dir_one` calls `sd_id128_get_boot` before creating private directories. | `/proc/sys/kernel/random` uses XNU's actual boot-session UUID and native CSPRNG. `procidentity` passed root/nonroot native qualification on A72E176D and the later 31A69145 regression matrices. Do not populate files in the macOS root to imitate procfs. |
| Abstract Unix IPC | Opaque length-delimited keys, embedded NUL bytes, duplicate-bind errors, exact-name connect, queue/accept behavior and release/rebind after last close. Required by sd-bus client description binds. | Native Unix socket queues plus domain-scoped address ownership, connected to actual socket lifetime. No pathname substitution, ignored bind, private accept queue or userspace relay. Qualified by the A72E176D and 31A69145 service IPC matrices. |
| Credentials and transferable handles | Stream send-time credentials differ from immutable connection credentials. Pidfds survive stream and datagram transfer, originals close, CLOEXEC is atomic, signal authorization and target-exit readiness remain valid in another process. | Native kauth credentials, fileglob internalization/externalization and Unix GC. Preserve the actual pidfd process identity and domain checks. Do not reuse the shim's socket surrogate. The prepared stream send-time credentials and stream/datagram pidfd transfers pass on A72E176D and 31A69145; explicit credentials and untested inheritance cases remain unsupported. |
| Mount reporting and notification | A child mounts real tmpfs, exits, and its parent sees the mount through a held mountinfo fd, receives POLLPRI/POLLERR, reads the update and observes remount/unmount. Linux polling itself acknowledges each generation; a read does not clear notification. | Native VFS publication/unmount and domain-visible generation tracking; native kqueue wakeups with per-open observation state. The existing mount topology snapshot is insufficient without the notification contract. No fake successful mount or polling daemon. |
| Other configured socket and filesystem events | The catalogue includes ListenSequentialPacket and ListenFIFO. Prepared tests cover seqpacket record boundaries and abstract listen/accept lifetime, protocol-specific abstract ownership, FIFO epoll wakeup, Unix queue queries, RDHUP, and directory create/rename/delete watches with paired rename cookies. | Native protocol/queue semantics, FIFO vnode filters, VFS lifecycle notifications and inode/path identity. Do not map seqpacket to a byte stream or silently discard directory changes. These still need native implementations/qualification. |
| Service authority and capability ABI | Version negotiation, per-process capability state, fork isolation and a real denied chown after dropping CAP_CHOWN while retaining UID 0. The parent's authority stays intact. | Enforcement must cover native authority and any Darwin/Mach entry path available to a Linux task. A capset cache that leaves native root authority available is invalid. Existing native UID/GID drops do not implement this model. |
| OOM and resource policy | Original journal, broker and udev units request -250, -900 and -1000. Prepared Linux tests cover readback, privilege rules, inherited descriptors and denied unprivileged negative adjustment. | An enforced native memory-pressure policy is required. Storing a number alone is insufficient. The prepared permission test does not prove victim selection, and no XNU OOM-policy implementation is qualified. Keep native accounting and policy ownership with XNU. |
| Runtime directories and sandbox setup | Correct mkdir/open/chown/mode, safe path traversal, read-only mounts, lifecycle and cleanup for each captured RuntimeDirectory/PrivateDevices/ProtectSystem request. | Reuse the existing native VFS/credential/mount tests, and extend them for the actual unit directives. A service reaching ExecStart after a sandbox fallback does not qualify the requested isolation. |
| Network and device services | Original networkd/resolved socket requirements include AF_INET/AF_INET6, route-netlink and capabilities. Udev needs actual device events; optional audit/SELinux options may use truthful unsupported fallbacks. | Native socket/ifnet/route and Apple device state are the backends. Quiet substitute netlink sockets and synthetic hardware success are invalid. These remain later integration requirements, not transport-checkpoint capabilities. |

The current original units explicitly request these interfaces. The catalogue
also retains other directives rather than silently discarding unfamiliar ones.
Before promoting a batch, compare the live root's catalogue with this prepared
input and assess changed service requirements.

## Promotion sequence

1. Preserve FED604C5 and its 31/33 qualification evidence.
2. Finish each grouped native backend and compare the prepared ELF behavior.
   Retain first failures, exact kernel/source hashes and native Darwin controls.
3. Exercise original journal/broker/userdb/logind units. Require actual D-Bus
   replies, inherited activation listeners, stable service processes and notify
   handoff; unit log messages and zero supervisor status alone are insufficient.
4. Require original login/PAM/getty restart, working mount units and bounded
   service cleanup. Recheck the complete default and experimental regressions.
5. Continue through network configuration/DNS and installation/recovery round
   trips on the case-sensitive APFS target, then isolated XNU/Arch update gates.

`prepared-evidence.json` records Linux preparation only. No full-init, native
service, networking, installer or physical-hardware gate is promoted by it.

References: the working shim's `BOOT_TO_INIT.md`,
`docs/LOGIND-SESSION-PIDFD.md`, `src/net.c`, `tests/guest-mountapi.c`,
`tests/guest-umount2.c` and transferable-pidfd regressions; systemd v262.2
`src/core/namespace.c`, `src/core/execute.c` and
`src/libsystemd/sd-bus/bus-socket.c`; Linux v6.8 `drivers/char/random.c`.

## Prepared bus-event continuation

`prepare.py` also builds `bus_event_probe.c`: original libsystemd authenticates
both sides of a Unix socketpair, attaches both buses to sd-event, dispatches a
method call and returns a checked reply. The dependency library digest matches
the installed Arch root (9dc37013ca5954ae024708333299b500112d4b0beb6b31ee6e7cd0199e5dfeab).
`prepare_events.py` freezes those dependencies and reruns the same ELF inside
that copied root. `diagnose_events_vm.py` verifies every copied dependency,
uses an isolated VM directory and records failure as well as success.

The shared raw `sockets/zero_events_probe.c` covers zero-interest ADD, unread
payload without a reported event, full-close HUP with repeated level delivery,
MOD to data readiness, and RDHUP-only ONESHOT with explicit rearming. Run the
reference and native tools with `--event-state`. Both prepared fixtures pass
Linux. On A72E176D the raw fixture rejects zero-interest ADD; the unchanged
libsystemd fixture reports SERVER_ATTACH=-95. `event-preparation.json` retains
both failures with all ten resource counts zero. No native reply gate is
promoted. This reproduces the visible systemctl event-loop attachment failure
without another boot or a replacement bus implementation.

The next backend needs a native socket-lifecycle predicate, retaining HUP/ERR
even with no requested data events. Native state subscriptions must not report
ordinary unread data, spin on writable sockets, or inherit EVFILT_SOCK's
single-delivery lifecycle behavior where Linux requires repeated level events.
RDHUP-only one-shot subscriptions must disable every registered native filter
and MOD must rearm them. Preserve native socket/fileglob/knote ownership.

## Native event-loop checkpoint

31A69145 passes the prepared zero-interest/one-shot ELF as root and UID 65534,
and the original-library peer-bus reply fixture. Both full matrices pass:
35 default groups and 37 experimental groups, with all ten resource counts zero
before the live console is restored. The native socket observer subscribes to
the socket's own knote list, retains native fd-close teardown and reads actual
socket state. It does not inherit Darwin's single-delivery lifecycle behavior
or register ordinary read/write filters for zero-interest sockets. One-shot
delivery disables every registered filter; MOD rearms them.

Original systemctl now receives status/property and ListUnits replies from the
live PID 1 private bus. `failed-units-31a.json` records the 27 remaining failed
units from that reply. dbus-broker still fails at 206/OOM_ADJUST; the private
manager connection does not establish a healthy external broker or full init.
The original getty/login/Bash console accepts commands with WindowServer absent.
[Event evidence](event-evidence.json) binds these claims to the exact candidate,
source audit, original library, regression matrices and console log digest.

The source audit now also binds the raw-kernel UUID and SHA256 in the completed
build and linked collection. A previous collection left behind after rebuilding
cannot qualify based on matching source hashes alone. Six regression tests
cover matching identity, stale UUIDs, altered binaries and invalid/missing
metadata. The socket-only guard is assembled by the mounts overlay; the earlier
reactor source profile composes without that backend (a separate reactor-only
binary rebuild is not claimed by this checkpoint).

## Prepared mount-unit continuation

[`unit-failures-31a.json`](unit-failures-31a.json) retains the actual Result and
ExecMainStatus properties of all 27 failed loaded units, obtained through
original systemctl on the live PID 1 private bus. This distinguishes direct
execution/setup failures from sockets failing because their service hit a
start limit. It does not establish that every failed unit has one cause.

The [`mountnotify`](../mountnotify/README.md) matrix is prepared before changing
the mount observer. Both mount APIs already pass native child-exit visibility,
real read-only remount and EROFS enforcement; ppoll and epoll priority
notification fail on 31A69145. Linux reference tests additionally establish
acknowledgment on polling, rather than persistent readiness until a read.
The native backend must preserve that distinction.


75FEC966 now passes the six expanded raw mount-observation contracts and the
41/43 regression matrices. Its new mount-record counters exposed stacked tmpfs
mounts missed by the former single-layer supervisor cleanup; that failure and
the bounded cleanup correction are retained in the
[mount observer evidence](../mountnotify/evidence.json). Original tmp.mount
still fails protocol because libmount's monitor initialization returns -95.
The new original-library fixture passes all three Linux modes and reproduces
that exact native failure, with identical installed-library bytes and clean
teardown. Edge-triggered mount reporting, nested epoll and general filesystem
watches belong to that remaining integration batch; no original mount-unit or
full-init gate is promoted.

## OOM adjustment

The Linux proc control `/proc/self/oom_score_adj` applies the calling
process's setting to XNU's native memorystatus priority. The process binding
retains the exact Linux value and the privileged floor through fork and exec.
Current effective UID authorizes changes below that floor, including writes
through descriptors opened before a UID drop. Linux capability sets remain a
separate requirement. Numeric proc paths can be read within the domain and
writes apply only to the caller's own process. Signed decimal scores from
-1000 to 1000 are supported. The extreme negative value requests the highest
band used by this mapping, rather than a Linux-style exemption from eviction.

Build the pinned Linux reference and run the same ELF against the candidate:

```sh
python3 experiments/xnu-linux-abi/service_boot/prepare_oom.py
python3 experiments/xnu-linux-abi/service_boot/diagnose_oom_vm.py
```

The native test reads the effective band independently using Darwin's
memorystatus list. It verifies band 189 after exec with an inherited score
of -900, and band 142 after an unprivileged write of 250. It also checks
that invalid values and bad user pointers leave the score alone, and checks
that the privileged floor survives a credential change. These tests measure
the live kernel's configured ordering. They do not induce actual eviction
or prove complete Linux OOM selection.

The original systemd run on 7F9E5551 progressed beyond 206/OOM_ADJUST.
Journald reached 233/RUNTIME_DIRECTORY and dbus-broker reached
227/NO_NEW_PRIVILEGES. The 48-group regression run includes the independent
band check and original systemd/getty/login restart. See
[oom-evidence.json](oom-evidence.json).

## Exec privilege and runtime directory metadata

`PR_SET_NO_NEW_PRIVS` marks a Linux process permanently. Fork and exec
preserve the flag, and Linux proc status reports it. Native exec strips
set-ID bits for a restricted process, blocks Mach-O activation, and runs
the native MAC checks. The credential update accepts compatible labels
and refuses changes reported by MAC as disjoint. ELF file capabilities
are outside the current loader's supported feature set.

Linux `fchownat` and `fchmodat2` can modify the held vnode through an
empty path and `AT_EMPTY_PATH`, with native ownership and MAC checks.
The descriptor may be an `O_PATH` descriptor. The empty-path cwd form
still returns unsupported.

On non-creating, non-truncating opens, `O_NOATIME` requires root or file
ownership. It belongs to the open file description and uses XNU's native
per-thread VFS atime policy during data and directory reads.

```sh
python3 experiments/xnu-linux-abi/service_boot/verify_exec_policy.py
python3 experiments/xnu-linux-abi/service_boot/verify_exec_policy.py --native
```

The same ELF verifies metadata on a held directory after rename, atime
and open flags on directory reads, non-owner denial, the irreversible
prctl flag, and the credentials of an unprivileged child after set-ID exec.

On F106A7D8, journald progressed from `RUNTIME_DIRECTORY` to
`LIMITS` at `RLIMIT_RTPRIO`. The original dbus-broker executable was
invoked and exited with status 1. The VM test records 49 passing groups
across runs. Two full runs stopped when reporting scripts encountered
invalid UTF-8 in the raw PTY output. The targeted rerun with the corrected
reporters passed the manager, TTY job control, and login restart checks.
[Evidence](exec-policy-evidence.json)

## Realtime priority limit

The Linux personality has a fixed zero `RLIMIT_RTPRIO` ceiling. This
supports the restriction applied by systemd's `RestrictRealtime=` and
rejects attempts to raise the ceiling. XNU continues to own scheduling.
All AArch64 SVC instructions from a Linux ELF use its Linux syscall table,
including instructions with a nonzero immediate.

The exec policy fixture also verifies the zero limit through `getrlimit`,
`setrlimit` and `prlimit64`, checks error handling, verifies the ceiling
after fork and exec, and checks that an unprivileged realtime scheduling
request fails.

On F106A7D8, a temporary runtime drop-in captured the original D-Bus
broker's stderr. `launcher_open_journal` received `ECONNREFUSED`, then
`dbus-broker-launch` exited with status 1. The diagnostic removed its
drop-in after capturing the failure.

On 6A3F5C71, the full VM qualification passed all 49 checks, including
TTY job control and original systemd/getty/login restart. All cleanup
counters returned to zero. Journald passed the resource-limit setup and
failed at `228/SECCOMP`. Userdbd reached `218/CAPABILITIES`. The runtime
report and raw logs are under `out/qualification/1795844216108978000`.

## MemoryDenyWriteExecute

Systemd's `228/SECCOMP` exit on 6A3F5C71 came from
`PR_SET_MDWE` in `MemoryDenyWriteExecute=`. The Linux personality now
stores that policy alongside the native address space's Linux metadata.
Writable-executable mmap requests are denied, and native VM range
preflight rejects execute gains against the locked entries. The original
loader and kernel signal trampoline still install their own executable
pages. The Linux setting is sticky and follows the address space across
shared-map vfork, with Linux's inheritance rules for fork and exec.

The same exec-policy ELF passed on Linux and VM kernel 62697E10. It
checks writable-executable denial, mixed-protection ranges, previously
executable mappings, both inheritance modes, and signal delivery after
enabling MDWE. This exercises `PR_SET_MDWE` and `PR_GET_MDWE`.

All 49 VM qualification groups passed with zero live resources at
cleanup. Original systemd enabled MDWE and executed journald. Journald
then exited with status 1. A temporary diagnostic drop-in captured
`Failed to enable SO_TIMESTAMP: Protocol not available`, followed by
journald's `ERRNO=92` notification. The drop-in was removed after the
capture. Userdbd still exits at `218/CAPABILITIES`. The qualification
logs are under `out/qualification/1795845306291193000`, and the direct
journald trace is in the VM kernel's checkpoint.

## Unix datagram timestamps

The Linux Unix socket ABI supports `SO_TIMESTAMP` and `SO_TIMESTAMPNS`.
The kernel records wall time with the native datagram as it enters the
receive queue. Receive translates that metadata to the selected Linux
control-message layout. It uses the receive time for older records queued
before timestamps were enabled. The Linux reference and VM service IPC
fixture check timestamp and credential delivery together, peek, changes
to the selected timestamp format, control truncation and disabling the
option. Both root and non-root runs passed.

On 87E8D581 all 49 VM checks passed. Journald progressed through timestamp
setup to initializing its sequence-number file, where it reported
`Failed to map main seqnum file: Function not implemented`. The
qualification logs are under `out/qualification/1795845980010829000`.

On 482D01D1, Linux `fallocate` reports `EOPNOTSUPP` on the fallback
path. The observed syscall return changed from `-38` to `-95`.
Journald's original glibc continued through sequence-number storage and
journald stopped at opening `/proc/sys/kernel/hostname` with `ENOENT`.
All 49 qualification groups passed. The full-init gate remains pending.
The qualification logs are under `out/qualification/1795846660239485000`.

On D59D8C34, Arch's original systemd set the Linux domain hostname and used
it in the console login. The Linux reference and two VM domains agreed on
`uname`, proc hostname reads and the `EPOLLERR` notification journald uses.
The native Darwin hostname stayed the same. The proc hostname is read-only;
`sethostname` changes the Linux domain's value.

Original journald passed hostname setup and failed opening its runtime
journal with `ENOSYS`. The journal trace and kernel error ring are preserved
under `out/checkpoints/d59d8c34-e394-3a2a-9e92-b480e2b9ebe4`. The ring
includes syscall 70 (`pwritev`) returning `ENOSYS` during the retry.
All 49 qualification groups passed, including original systemd getty/login
and restart, under `out/qualification/1795847521854246000`. The full-init
gate is still pending.

On 1F8F8565, native XNU vector I/O passed the Linux file fixture and all
49 VM qualification groups. Original Arch journald wrote its runtime
journal, sent `READY=1`, and returned a message sent through `systemd-cat`
when queried with `journalctl`. Original systemd reached `multi-user.target`
with failed units still present. The D-Bus broker failed to register its
directory watch. Original logind and udevd failed to open a udev monitor.
See `out/qualification/1795848257637192000` and
`out/checkpoints/1f8f8565-910e-327d-81e3-7c54e05c847d`.

On 8BF16AAF, the original D-Bus launcher accepted its directory watch
and sent `READY=1`. It subsequently failed the controller's `AddName` call
with `ENOTCONN`; `busctl --system list` then failed to connect. Journald
stayed active. All 49 qualification groups passed under
`out/qualification/1795849208702727000`. The service journal and inotify
test receipt are in `out/checkpoints/8bf16aaf-451d-36c9-99d0-3c6569c683ef`.

On 1A5E4F25, all 49 qualification groups passed with native
`SO_PEERGROUPS`. A probe reproduced the original launcher's libcap-ng
credential failure: `capget` returned `ENOSYS` and the attempted UID/GID drop
left the child at UID/GID 0. In a separate diagnostic, a child dropped to
the dbus account using the existing native credential calls and executed
the original broker. That broker consumed the peer's group snapshot and
created its signal descriptor. Its edge-triggered epoll registration of
that descriptor returned `EOPNOTSUPP`, before the `AddName` reply.
The original system bus is still unavailable. See
`out/qualification/1795850332563351000` and
`out/checkpoints/1a5e4f25-be28-35f1-a57b-4f626da2711c`.

On 5A793073, all 49 VM qualification groups passed, including original
systemd getty/login and TTY job control. The isolated Arch broker running
as the dbus account passed signal registration and entered its controller
event loop. It reached the controller write, where syscall 269
(`sendmmsg`) returned `ENOSYS`. The `AddName` call did not complete.
The original launcher still fails its libcap-ng credential drop. See
`out/qualification/1795851032653418000` and
`out/checkpoints/5a793073-f484-35c0-be20-4628c7c5dc38`.

On 9E47F0DA, the isolated Arch broker running as the dbus account replied
successfully to the original libsystemd client's `AddName` call and stayed
running until the probe stopped it. The Linux and XNU probes both returned
`direct_broker_AddName=1`. The original systemd service still fails during
the launcher's libcap-ng credential transition, and the full boot gate
remains pending. All 49 VM qualification groups passed under
`out/qualification/1795851639568363000`. The broker and Linux reference logs
are in `out/checkpoints/9e47f0da-2b13-3f63-9227-7c2e336c8de4`.

## Original launcher credential contract

`python3 service_boot/trace_launcher.py` traces Arch's packaged launcher in
the Linux reference container. It gives the launcher a system-bus listener
and a journal socket, then requires a real `busctl --system list` reply.
The reference launcher and libcap-ng hashes match the files on the VM's
Arch root. The command records the package versions, hashes, and traces
in `out/service-boot`.

Without `CAP_AUDIT_WRITE`, the broker child enables keepcaps, narrows the
effective and permitted sets to `CAP_SETGID` and `CAP_SETUID`, changes all
three GIDs, clears the supplemental groups, and changes all three UIDs.
It disables keepcaps, clears all capability sets, and execs the broker.
With audit authority, it retains only `CAP_AUDIT_WRITE`, raises it into the
ambient set, and the broker sees it after exec. Both Linux paths passed.

The policy fixture also checks the authority behind that transition.
While the child still has UID 0 and holds only the two identity capabilities,
changing a file owner is denied. Its parent can change the same file owner.
After the irreversible ID change and final capability drop, the child cannot
restore either the previous capabilities or UID 0. The fixture passed on
Linux. XNU candidate 9E47F0DA still returns `ENOSYS` from `capget`.

On 92F5793F, XNU passed the set-ID transition fixture, including denied
`fchown` with effective UID 0, the native UID/GID and group updates,
retention of permitted capabilities across the UID change, and final
removal of those capabilities. The original launcher got far enough to
exec the broker. The broker then asserted on its CPU-time clock and the
launcher logged an unsupported journal memory mapping. The system bus
reached its start limit and both `busctl` requests failed. The service
journal and kernel error ring are under
`out/checkpoints/92f5793f-3ab0-3eba-809c-08c2277786d4`. All 49 VM
qualification groups passed under `out/qualification/1795853086572489000`.

On 3A5FC394, the original Arch D-Bus unit stayed active. XNU supplied
process and thread CPU clocks and native shared memfd mappings for the
journal. `busctl --system list` showed systemd as PID 1 and the active
broker launcher. `GetId` returned a bus ID before and after requesting
`org.freedesktop.locale1`. The locale service activation reached systemd,
which failed with 218/CAPABILITIES before execing localed. Logind and
udevd also remained failed. The bus reply, activation result and console
log are in `out/checkpoints/3a5fc394-e08b-377e-819e-d578b5010405`.
All 49 VM qualification groups passed under
`out/qualification/1795853737948320000`. The original systemd login
fixture now also requires a successful system-bus name listing and ID
reply after getty starts its second shell.

On 837B5476, systemd applied localed's empty capability bounding set and
execed the original Arch service. Both D-Bus introspection and a read of
`org.freedesktop.locale1.Locale` succeeded. The read returned
`LANG=en_US.UTF-8` from the test root. The original broker and journald
remained active. The identity fixture also confirmed that removing only
`CAP_SETPCAP` preserves the file-ownership authority journald retains,
while preventing further bounding-set drops. See
`out/checkpoints/837b5476-cf63-3f5e-987e-30480054a9a5`. Logind still
encounters an unsupported partial capability set at exec, and udevd
remains failed. All 49 VM qualification groups passed under
`out/qualification/1795854613317681000`. The automated systemd login
test now activates locale1 and requires a successful Locale property read.

Candidate `8ECA313F-A282-361C-A68D-8B5D70017D90` gets the original logind
through exec. Its journal records a fatal `EAFNOSUPPORT` while creating udev
watchers and an earlier, nonfatal watch failure on `/var/run/utmp`.
`systemd-udevd-kernel.socket` is still failed. The same console session
returned `LANG=en_US.UTF-8` from the original locale1 service. See
`out/checkpoints/8eca313f-a282-361c-a68d-8b5d70017d90/original-logind.log`.
The shared Linux and XNU identity probe confirms the CHOWN-only profile
can change numeric ownership and cannot bypass file read permissions,
change its UID or GID arbitrarily, or further reduce the bounding set.
All 49 VM qualification groups passed under
`out/qualification/1795855206507767000`, including the original Arch
getty/login, system bus, locale1 activation, and terminal job control.

The next socket batch implements domain-scoped kernel uevent subscriptions
and delivery through XNU datagram queues with Linux addresses and sender
credentials. A scoped CPU sysfs change drives the kernel event in the
focused fixture. The original udevd process ran on `88BF9CBB`, but the stock
kernel socket required `SO_REUSEADDR` and logind required a classic packet
filter. The following build, `62A337B7`, had both original udev sockets and
logind running. It created seat0 and registered a TTY session via the original
PAM login. `login1.Manager.IdleHint` returned a boolean on the system bus.
`out/checkpoints/62a337b7-8f68-3812-8fbc-db952c082b3f/service-health.log`
records the live units and the 16 failed units, including the per-user
manager at its cgroup delegation step. The focused filter probe on that
build caught an incorrect return on detach, corrected in `5E146BF5`.
The scoped producer covers CPU change events. I/O Kit hotplug and the udev
userspace multicast publisher remain separate work.

Candidate `4F685A35` applies numeric ownership and mode changes to individual
cgroup control files through native XNU VFS. A delegated nonroot task can
create a child and migrate inside its subtree. Migration across a common
ancestor without write access is denied. The inotify batch delivers inode
and named parent metadata events and supports watching a symlink itself.
The original `user@0.service` and its user default target are active, and
both ask-password path units are waiting. `loginctl` lists the original TTY
and user-manager sessions. A PAM helper still aborts at `sigwait`.
`out/checkpoints/4f685a35-f239-3227-9b93-d3b191af7ddd/service-health.log`
records 13 failed units. All 49 baseline regression groups passed under
`out/qualification/1795857844662437000`.

The `3145ABE7` login replay exposed a forced-unmount lifetime bug. The saved
panic resolves to `rd_cg_reclaim` during a systemd process's descriptor cleanup.
Candidate `139D5A8D` retains the cgroup mount state and domain tree until its
last vnode is reclaimed. A replay completed the same timeout teardown without
panicking, and every sampled resource counter returned to zero. The login
fixture then waited for the actual foreground Bash prompt so it would skip
noninteractive boot scripts using the same binary. It verified two distinct
original getty/login sessions, a system-bus reply and locale1 activation.
See `out/checkpoints/139d5a8d-c9f9-38f0-b811-ff7bb2bd5227/login-acceptance.log`.

The `139D5A8D` boot also exercises blocked signal waits for the PAM helper,
native task I/O priority for the shadow check, and the original static PIE
Arch `ldconfig` with its libc-managed TLS. The real `shadow.service`,
`ldconfig.service`, and `systemd-update-done.service` complete successfully.
The Linux reference and XNU VFS fixture cover data and metadata flushes,
nanosecond timestamps, `UTIME_OMIT`, held file descriptors, and symlink
updates. The candidate's `durable-file-acceptance.log` and `login-acceptance.log`
record the fixture and original unit results.

Candidate `745340DF` passes all 49 VM qualification groups and returns every
tracked resource count to zero. Native FIFO creation and readiness activate
`dm-event.socket`. Native file locks and interval timers let the stock
`systemd-update-utmp` complete. Socket timeouts and pidfd identity queries let
userdbd watch its children. The service still fails in its worker launch.
The older Linux reference kernel passes the pidfd lifecycle fixture and reports
its identity ioctl unavailable. The same fixture verifies that ioctl under XNU
as root and as a nonroot user. See `out/qualification/1795862140999820000` and
`out/checkpoints/745340df-4aee-332a-8add-735946e6a76b/service-health.log`.

Candidate `A9C81413` allows `faccessat2(AT_EMPTY_PATH)` to check the actual
worker executable through XNU VFS. The original userdb service and socket are
active, and a stock `userdbctl` query returns the root record through its
multiplexer. Native socket fixtures verify IPv4 TCP and IPv6 UDP loopback for
root and nonroot Linux processes. All 49 VM qualification groups passed.
Four units still fail at boot: resolved, its two sockets, and the coredump
socket. See `out/qualification/1795862507742970000` and the service health
and socket acceptance logs in `out/checkpoints/a9c81413-17d1-3c4b-913b-59918e9e6faa`.

Candidate `C31AAD3F` exposes read-only netlink link and address dumps backed
by XNU's current interface and address tables. The stock Arch `ip -brief
address` and its JSON form returned the VM's real loopback and attached
interfaces. The shared Linux/XNU fixture exercises multipart replies, the
zero-filled attribute buffer used by iproute2, and a non-consuming datagram
length probe. Blocking Arch TCP reached the Arch Linux ARM HTTPS endpoint.
Stock curl still failed while fetching `SO_ERROR` after nonblocking connect,
and name resolution remained unavailable with the default installer setup.
See `out/checkpoints/c31aad3f-fd7c-36b1-90db-6cde99174bb1` for the live
service report and the native and Arch connection checks.
All 49 VM qualification groups passed on this build, and all tracked resource
counters returned to zero. See `out/qualification/1795863761589362000`.

Candidate `DD3E6440` fixes the native `SO_ERROR` kernel copyout and the
Linux poll request for normal write readiness and priority events. The boot
clock ABI now provides coarse realtime and monotonic clocks. The original
Arch curl returned HTTP 200 from the Arch Linux ARM server with a supplied
IP and normal certificate verification. The stock installer resolver
remains unavailable. Direct testing with a temporary resolver file also
failed in Arch, while the native side received an answer from the same VM
DNS server. The original user manager is active in its delegated cgroup.
Its CPU usage property is still unset on this build. See
`out/checkpoints/dd3e6440-a5a9-3831-9b72-66f23f7707b0/service-health.log`.
All 49 VM groups passed and all tracked counters returned to zero in
`out/qualification/1795864690399460000`. The adjacent public XNU source tag
`xnu-12377.101.15` composes the updated overlays in the source-only audit.

Candidate `4E8A1381` lets native INET receive discard internal flow
ancillary records while preserving the Linux Unix-socket control path.
Arch user processes received valid DNS answers over connected and
unconnected UDP sockets from the VM's configured gateway. Stock
`getent` and hostname-based curl still failed with a temporary resolver
file, while curl with a supplied address continued to return HTTP 200.
Glibc's resolver requires extended ICMP error reporting on its UDP
sockets when it opens them.
[Glibc change adding that requirement](https://sourceware.org/pipermail/glibc-cvs/2019q1/066411.html)
See `out/checkpoints/4e8a1381-c462-3d86-94db-bca6abb2a646/service-health.log`.
All 49 VM groups passed on this build, and all tracked resource counts returned
to zero. See `out/qualification/1795865450426910000`.

Candidate `0637A641` adds native Unix `SOCK_SEQPACKET`. XNU queues each
message as a record and enforces its send buffer limit independently of the
space currently available. Linux and XNU probes cover pathname listen and
accept, socketpairs, empty records, peeking, truncation, sender credentials,
descriptor passing, and recovery after a full queue. The stock Arch
`systemd-coredump.socket` is active and listening at `/run/systemd/coredump`.
Core dump capture and storage remain unqualified. The three failed units
in this boot are `systemd-resolved.service` and its two sockets. See
`out/checkpoints/0637a641-0d32-3b67-9a0e-8478f3f7e28a`.
All 49 VM qualification groups passed, and all tracked resource counters
returned to zero. The adjacent public XNU tag passed the source-only audit.
See `out/qualification/1795867210579234000`.
