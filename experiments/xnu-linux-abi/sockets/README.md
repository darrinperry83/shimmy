# Native Unix sockets

The service IPC batch adds native Unix streams, pathname listen/connect/accept,
immutable SO_PEERCRED and SO_PEERGROUPS snapshots, and regular-file SCM_RIGHTS transfer. Native
Unix queues and garbage collection retain descriptor ownership. Accept and
MSG_CMSG_CLOEXEC flags are set before publishing descriptors. The shared
Linux/XNU fixtures cover partial reads, half-close/EOF, readiness, peer exit,
truncation, failed copyout and process exit with open or unaccepted sockets.
SO_REUSEADDR and listener queries use actual native state.

`sendmmsg` holds the native socket once per call and sends through the same
path as `sendmsg`. It writes back the byte count for each completed message
and stops after a short stream write so a later message cannot overtake its
unsent bytes. The shared fixture passed as root and as UID 65534 on Linux
and XNU candidate 9E47F0DA. It covers ordered sends, the completed count
after a later failure, descriptor passing, a failed length copyout after
delivery, and a short nonblocking write.

Peer supplementary groups use the same authorization-backed group view as
`getgroups`. The socket retains the snapshot from listen, connect or socket-pair
creation. When the supplied buffer is too small, SO_PEERGROUPS returns ERANGE
and writes the required length without copying the group list. The shared
fixture checks this behavior and verifies that later credential changes leave
the peer snapshot intact.

Queued connections rejected by the domain/credential hook must use native
soabort and a final reference-dropping unlock. Calling sofreelastref directly
on an attached PCB leaves it locked and queued. The native-only foreign-listener
fixture checks repeated refusals, an empty accept queue and zero live resources;
its refusal policy is an explicit interoperability boundary, not Linux behavior.
The earlier failed candidates and their socket-close panics remain archived.

```
python3 experiments/xnu-linux-abi/sockets/verify_streams.py
python3 experiments/xnu-linux-abi/sockets/verify_streams.py --teardown
python3 experiments/xnu-linux-abi/sockets/verify_streams.py --foreign
python3 experiments/xnu-linux-abi/sockets/diagnose_streams_vm.py
python3 experiments/xnu-linux-abi/sockets/diagnose_streams_vm.py --teardown
python3 experiments/xnu-linux-abi/sockets/diagnose_streams_vm.py --foreign
```

See [BOOT-BATCH.md](BOOT-BATCH.md) for service-level acceptance and remaining
boundaries. Transport checks alone do not qualify a D-Bus exchange or init boot.

## Datagram contracts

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
credential translation is rejected. Datagram ancillary descriptor passing is
rejected before native queues accept it.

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

The original datagram fixture alone does not qualify the continuation below.
Seqpacket sockets, SCM_RIGHTS with MSG_PEEK or nontransferable native descriptor types,
explicit credential messages, Internet/netlink transports, full Linux
socket-buffer sizing, MSG_TRUNC input semantics, concurrent option changes,
queue exhaustion or the full socket/networking ABI. Native pathname capacity
is smaller than Linux's maximum; overlong addresses are rejected.


The prepared continuation is `service_probe.c`, run with
`python3 sockets/verify_streams.py --service` and then
`python3 sockets/diagnose_streams_vm.py --service`. A72E176D passes exact
108-byte abstract addresses, stream socketpair send-time credentials, pidfd
transfer over both Unix transports, queue lengths and half-close readiness.
The unchanged raw ELF passes root and UID 65534 on Linux and XNU. The candidate
also passes 33 default and 35 experimental groups; all ten final resource
counts are zero. The visible original systemd login shell accepts commands
with WindowServer absent.

[service-evidence.json](service-evidence.json) records the scoped proof and
retained failures. One initial nonroot abstract connect failure remains
unexplained despite twelve later passing pairs and both complete matrices.
Abstract autobind, seqpacket/FIFO behavior, explicit credential sends, rights
with MSG_PEEK, listener credential-option inheritance and RDHUP-only ONESHOT
need further work/qualification. A systemctl connection now reaches native
accept, but PID 1 fails event-loop attachment with EOPNOTSUPP, so its private
D-Bus exchange remains unqualified. Original dbus-broker now reaches child
setup and fails OOM_ADJUST. Full init, networking and installation remain
separate gates.


The subsequent 31A69145 event-loop checkpoint implements native socket
lifecycle subscriptions for zero data interests and RDHUP-only ONESHOT. Its
prepared original-libsystemd peer request/reply and root/nonroot raw fixtures
pass, followed by all 35 default and 37 experimental groups. Original systemctl
also receives real PID 1 status/ListUnits replies in the visible console.
See [event evidence](../service_boot/event-evidence.json). The earlier A72E176D
failure remains recorded above; full init and the external broker still fail
their separate acceptance gates.

The Internet socket probe exercises `IP_RECVERR` and `IPV6_RECVERR` on
connected and unconnected UDP sockets. A datagram to an unused loopback
port yields `EPOLLERR` and `SO_ERROR`. The Linux `recvmsg(MSG_ERRQUEUE)`
record remains readable after `SO_ERROR` is consumed, and carries the ICMP
origin, destination and offender. The same probe runs as root and UID
65534 on the VM, with an AArch64 Linux reference. Error records use the
payload bytes quoted by the native ICMP packet. This scope covers native
ICMP delivery and epoll readiness. Linux-local errors and poll error
readiness remain separate work.

## Route netlink

Native XNU link, address and routing table changes feed the Linux route socket
multicast groups for links, IPv4 and IPv6 addresses, and IPv4 and IPv6 routes.
Linux subscribers receive
the originating group in `sockaddr_nl` and, when requested, a
`NETLINK_PKTINFO` control record. Unicast dump replies report group zero.
The routing callbacks copy event state before returning. A kernel worker
delivers the records through the existing socket queues. IPv4 address events
come from the native address operation, including installations and removals
that leave the connected route in place.

Route table dumps use XNU's native routing table reader. Linux callers can
enumerate IPv4 and IPv6 routes with their destination prefix, output interface,
gateway, and main or local table. Route notifications use the same
encoding as the dump. The kernel captures the native entry before its
deletion, and captures the final interface after a routing socket addition.

Inside the test Linux userspace, run
`python3 sockets/route_table_probe.py GATEWAY INTERFACE` with the gateway and
interface from the native guest's `route -n get default`. The probe compares
the same default route through raw rtnetlink and stock `ip`.

Run `python3 sockets/route_probe.py` in the test Linux userspace. After it
prints `RDXNU_ROUTE_SUBSCRIBED`, add and remove the test address
`192.0.2.78/32` on the disposable guest's native loopback interface. The
probe checks both notifications, their packet metadata, and membership removal.

The `route_event_probe.py` test listens for IPv4 route addition, gateway
replacement and deletion, plus IPv6 route addition and deletion. It checks
the group in both the sender address and the packet information, then
unsubscribes. Run route changes only inside the disposable test system.

Route sockets accept the first 32 Linux multicast group IDs. XNU drives the
existing link, address, and route notifications. Netlink receive queues apply
validated classic BPF to both kernel replies and multicast datagrams.
Generic Netlink exposes the `nlctrl` family for lookup by name or ID and
family dumps. Requests for an unavailable family such as `nl80211` receive
`ENOENT`; Apple device drivers continue to own those devices.

`sockets/netlink_setup_probe.py LOOPBACK` checks the group subscriptions and
filter used by stock networkd, as well as Generic Netlink discovery and
acknowledgements. Use `lo` on Linux or `lo0` in the XNU guest.

Link dumps expose native bridge devices and their member interfaces.
`AF_BRIDGE` dumps enumerate members with their native master index. Neighbor
dumps read XNU's routing and link-layer cache, retain its address-scrubbing
policy, and use incomplete, stale, or permanent states based on resolution
and expiry. XNU gateways remain part of their routes, so the inventory of
standalone nexthop IDs is empty.

`sockets/native_topology_probe.py BRIDGE MEMBER PEER MAC` compares the
Linux view to an existing bridge, member interface, and permanent ARP entry.

## Ethernet packet sockets

`AF_PACKET` accepts `SOCK_DGRAM` and `SOCK_RAW` for a process with
`CAP_NET_RAW` on its explicitly assigned Ethernet interface. XNU transmits
frames through the native interface and supplies incoming packets from DLIL.
The socket supports EtherType selection, classic BPF, receive timestamps
and auxiliary packet data, and native multicast registration.

`sockets/packet_probe.py` exercises separate sender and receiver domains on a
disposable Ethernet pair. It checks cooked payloads, complete Ethernet
frames, filter rejection, packet metadata, and interface ownership.

## Processed udev events

Stock `systemd-udevd` sends processed device events to group 2 of
`NETLINK_KOBJECT_UEVENT`. RDXNU delivers these datagrams to subscribers in
the sender's Linux domain with the sending socket's port and the process's
credentials. Group 1 remains the source of kernel device events.
`sockets/udev_broadcast_probe.py --xnu` checks delivery, credentials, group
isolation, and rejection of unprivileged sends inside the disposable guest.

## Assigned interface control

The native root launcher can assign one attached interface to its new Linux
domain by writing the interface name to `kern.rdxnu_linux_network_interface`
before ELF exec. The VM systemd console exposes this as
`--start --systemd --network-interface NAME`. An interface has at most one
owner per attachment, and a recycled ifnet requires a fresh assignment.

The assignment grants `CAP_NET_ADMIN` within the Linux domain. With that
capability effective, `RTM_SETLINK` and `RTM_NEWLINK` can change `IFF_UP`
on the assigned interface by index. XNU applies the change through its
native interface and driver notification path.

`RTM_NEWADDR` and `RTM_DELADDR` manage IPv4 addresses on the assigned
interface. `RTM_NEWROUTE` and `RTM_DELROUTE` manage unicast routes in that
interface's XNU routing scope. Darwin supplies connected routes and selects
one route per prefix and scope. Linux route dumps and notifications preserve
the protocol, scope, metric and preferred source supplied for that native
route. Netlink delivers the change before the acknowledgement on subscribed
sockets. Administrative link-down removes the IPv4 routes managed through
Linux rtnetlink on that interface before publishing the link event. The DHCP
client manages lease timing. Explicit on-link IPv4 host routes stay installed
while XNU probes and ages their Ethernet neighbors. Route lookups and
notifications retain the Linux route identity when XNU learns the peer MAC.

`sockets/ipv4_config_probe.py MODE INTERFACE PEER` checks authority,
exclusive address creation, scoped route replacement and deletion, and the
route attributes in both multicast notifications and dumps. After `install`,
`resolve` checks native ARP on the disposable Ethernet pair and verifies that
replacing the on-link route preserves the learned neighbor. `down` checks route
removal and rejection of route creation on the down link.

The IPv4 renewal socket uses native XNU IP ToS and queue classes, with Linux
`SO_PRIORITY` readback. `IP_FREEBIND` permits binding before the IPv4 address
exists while retaining the native outbound source-address checks.
`sockets/dhcp_socket_probe.py` verifies the options and per-socket bind
permission in the disposable guest.

`sockets/link_admin_probe.py` checks netlink acknowledgements, link
notifications, denial of access to the second interface, and denial after
the process drops the capability. Run it with two disposable interfaces
and the appropriate native assignment for the selected probe mode.

## DNS stub sockets

Linux INET sockets use native IPv4 and IPv6 packet metadata and hop limits.
The socket ABI translates the ancillary layout, including the IPv4 TTL byte
that XNU supplies and the integer that Linux callers expect. Interface binding
applies to routing and receive lookup, and TCP connections inherit the listener
binding. The disposable VM launcher provisions the two resolver stub addresses
on native loopback before starting systemd.

`python3 sockets/dns_loopback_probe.py` exercises IPv4 and IPv6 UDP metadata
and reply sources, plus IPv4 TCP traffic through an interface-bound listener.
