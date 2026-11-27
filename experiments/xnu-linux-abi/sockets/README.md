# Native Unix datagram sockets

This batch implements Linux AF_UNIX/SOCK_DGRAM creation, pathname bind/connect,
datagram socketpairs, name queries, byte/scatter-gather sends and receives, shutdown, core integer
socket options and SO_PASSCRED. XNU owns socket/fileglob lifetimes, Unix path
lookup, credentials, socket buffers, blocking, wakeups and kqueue readiness.
Linux epoll attaches to the native socket filter. No userspace broker or private
payload queue carries these datagrams.

A socket sidecar is owned by its native fileglob and indexed by socket pointer
under a short spin lock. It is removed before the final native socket close.
There is no Apple socket/proc structure extension. When a receiver requests
credentials, the native Unix send path stamps the sender's real PID/UID/GID into
an internal native control mbuf. Linux receive converts this into SCM_CREDENTIALS;
it does not infer identity from a sender-chosen pathname. Cross-domain/personality
credential translation is rejected. Ancillary descriptor passing is rejected
before native queues accept it.

```
python3 experiments/xnu-linux-abi/sockets/verify.py --linux-reference
python3 experiments/xnu-linux-abi/sockets/diagnose_vm.py
```

The same raw ELF tests pathname/address conversion, descriptor flags and alias
ownership, native epoll readability, connected and addressed datagrams, scatter/
gather IO, sender identity after sender exit, peeking, payload/control truncation,
and nonblocking empty reads. The core runs with root and unprivileged native
credentials. A separate native-only ELF checks explicit unsupported boundaries.
Runtime evidence is accepted only for an audited live kernel and matching ELF
hashes. The pair tests additionally check failed-copyout descriptor slot reuse,
atomic descriptor flags, zero-length messages, native write delivery and fork
ownership. Receive-side SO_PASSCRED toggling is compared with Linux. Linux-owned datagrams
suppress Darwin's peer-close reset so an empty nonblocking receive remains
EAGAIN; a native supervisor control requires Darwin's ECONNRESET to remain intact.
`kern.rdxnu_socket_live` must return to zero after cleanup.

This does not qualify stream/seqpacket sockets, abstract names,
SCM_RIGHTS, explicit credential messages, Internet/netlink transports, full Linux
socket-buffer sizing, MSG_TRUNC input semantics, concurrent option changes,
queue exhaustion or the full socket/networking ABI. Native pathname capacity
is smaller than Linux's maximum; overlong addresses are rejected.
