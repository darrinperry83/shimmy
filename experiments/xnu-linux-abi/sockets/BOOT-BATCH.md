# D-Bus and service IPC batch

The working shim is the compatibility reference. Read `BOOT_TO_INIT.md`,
`docs/LOGIND-SESSION-PIDFD.md`, `src/net.c` and its socket regressions before
introducing replacement behavior. Its settled broker/login proofs establish
useful requirements; they do not establish an XNU implementation pass.

The E554 systemd console reports `dbus.socket` failing socket creation with
EPROTONOSUPPORT. The candidate backend adds native Unix streams and regular-file
descriptor transfer. D91 reached listener setup, where original systemd requires
SO_REUSEADDR; candidate 0B6 adds that native option and has booted in the VM.
The next acceptance is original service socket activation and a D-Bus exchange,
backed by native sockets and actual descriptor ownership.

D91 also produced a native Unix-socket close panic during one failed transport
probe. Later transport and teardown runs passed, but the triggering assertion
has not been identified. Preserve its checkpoint and panic report; subsequent
successful tests do not establish that this lifetime problem is fixed. The
probe now persists its failing CHECK before exiting to improve diagnosis.

0B6 qualification `1795828127729135000` passed startup and the focused stream
transport group, then panicked in the forced process-exit teardown group.
The last CHECK was client creation/connect; the exact failing syscall return
still needs capture. The saved panic resolves through `rd_sock_close`,
`soclose_locked` and `unp_lock`, with a mutex unexpectedly owned by the current
thread. Its exact collection and symbolication are archived in the 0B6
checkpoint. This candidate is not a qualified replacement for E554.

The rejected-connect rollback used `sofreelastref` on a newly attached,
incomplete queued socket. Without PCBCLEARING that routine returns without
detaching or unlocking the PCB. The listener can later encounter that locked
child during close. The replacement uses native `soabort` and releases the
creation reference with `socket_unlock`. C884 passes the 320 child-exit cases
and 64 root/nonroot cross-personality refusals with an empty native listener
queue and all nine cleanup counters at zero. Its full qualification nevertheless
fails systemd login: the event loop returns EOPNOTSUPP. Preserve that failure;
transport success alone does not promote a boot candidate.

The accompanying epoll batch removes the fixed 32-watch/result-capacity limits.
FED604C5 has booted and passes the expanded raw 96-watch and original Arch
libsystemd 96-source startup fixtures. It then passes all 31 default and 33
experimental qualification groups, including original systemd login/restart and
zero final resource counts. Original systemd reaches its D-Bus listener and
socket target, but dbus-broker still fails to spawn.
[stream-evidence.json](stream-evidence.json) records this bounded checkpoint;
a broker exchange and full init are not qualified.

| Contract from shim boot | XNU implementation and required proof |
| --- | --- |
| Unix stream socket, bind/connect, listen/accept | Native socket queues, permission checks, blocking/wakeup and epoll readiness. Accept flags must be installed before descriptor publication. |
| SO_ACCEPTCONN, SO_TYPE, SO_PROTOCOL, SO_DOMAIN | Query actual native socket state; a query must not accept or consume a connection. |
| SO_PEERCRED and SO_PASSCRED | Immutable connection identity and native send-time identity respectively, domain-scoped. Preserve identity after sender exit; never infer it from a pathname. |
| SCM_RIGHTS | Native fileglob transfer and Unix GC; correct Linux control layout, truncation, failed-copyout cleanup and MSG_CMSG_CLOEXEC. No private fd-number queue. |
| Broker privilege drop | Reuse native UID/GID/group updates. Implement capability ABI negotiation only with an explicitly enforced capability model; shim success/no-op stubs are not a security model. |
| Logind pidfd transfer | Native pidfd ownership and lifetime must survive transfer. Darwin rejects several native descriptor kinds; do not silently substitute an unrelated socket. |
| Socket activation | Original inherited listener, accept/connect/peer identity and original bus process remain alive during a bounded exchange and settle. |

Use shared Linux/XNU transport fixtures as the first gate: root and nonroot,
socketpair and pathname streams, accept/nonblocking/CLOEXEC, peer exit,
scatter/gather, half-close/EOF, native readiness, regular-file descriptor
transfer, truncation and failed-copyout slot reuse. Retain Darwin controls and
the existing datagram fixtures. Then run the original D-Bus unit and exercise
the actual bus; transport success alone is not a D-Bus or init-boot pass.

Native APIs improve on shim limitations: no proc_pidfdinfo polling is needed
to discover a listener, native credential checks remain authoritative, and
descriptor flags can be set before publication. Native unsupported boundaries
(seqpacket, abstract names, nontransferable file types and unimplemented
capabilities) must remain explicit until independently implemented and tested.
