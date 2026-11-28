"""Exercise rtnetlink packet-control data and native IPv4 address notifications."""
import socket
import struct

SOL_NETLINK = 270
NETLINK_ADD_MEMBERSHIP = 1
NETLINK_DROP_MEMBERSHIP = 2
NETLINK_PKTINFO = 3
NETLINK_LIST_MEMBERSHIPS = 9
RTNLGRP_IPV4_IFADDR = 5
TEST_ADDRESS = socket.inet_aton("192.0.2.78")
HEADER = struct.Struct("=IHHII")


def packet_group(control):
    for level, kind, value in control:
        if (level, kind) == (SOL_NETLINK, NETLINK_PKTINFO):
            return struct.unpack("=I", value)[0]
    return None


def contains_address(payload):
    offset = 24
    while offset + 4 <= len(payload):
        size, kind = struct.unpack_from("=HH", payload, offset)
        if size < 4 or size > len(payload) - offset:
            break
        if kind in (1, 2) and payload[offset + 4:offset + size] == TEST_ADDRESS:
            return True
        offset += (size + 3) & ~3
    return False


with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as route:
    route.settimeout(8)
    route.bind((0, 0))
    route.setsockopt(SOL_NETLINK, NETLINK_PKTINFO, 1)
    assert route.getsockopt(SOL_NETLINK, NETLINK_PKTINFO) == 1
    route.sendto(HEADER.pack(32, 18, 0x301, 22, 0) + bytes(16), (0, 0))
    saw_link = False
    while True:
        payload, control, flags, sender = route.recvmsg(32768, 64)
        assert not flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)
        assert sender == (0, 0) and packet_group(control) == 0
        offset = 0
        done = False
        while offset < len(payload):
            size, kind, _, sequence, _ = HEADER.unpack_from(payload, offset)
            assert HEADER.size <= size <= len(payload) - offset and sequence == 22
            saw_link |= kind == 16
            done |= kind == 3
            offset += (size + 3) & ~3
        if done:
            break
    assert saw_link
    route.setsockopt(SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, RTNLGRP_IPV4_IFADDR)
    mask = 1 << (RTNLGRP_IPV4_IFADDR - 1)
    groups = route.getsockopt(SOL_NETLINK, NETLINK_LIST_MEMBERSHIPS, 64)
    assert struct.unpack_from("=I", groups)[0] & mask
    print("RDXNU_ROUTE_SUBSCRIBED", flush=True)
    wanted = {20, 21}
    while wanted:
        payload, control, flags, sender = route.recvmsg(4096, 64)
        _, kind, _, _, _ = HEADER.unpack_from(payload)
        if kind not in wanted or not contains_address(payload):
            continue
        assert not flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)
        assert sender == (0, mask), sender
        assert packet_group(control) == RTNLGRP_IPV4_IFADDR
        wanted.remove(kind)
        print(f"RDXNU_ROUTE_EVENT_{kind}", flush=True)
    route.setsockopt(SOL_NETLINK, NETLINK_DROP_MEMBERSHIP, RTNLGRP_IPV4_IFADDR)
    groups = route.getsockopt(SOL_NETLINK, NETLINK_LIST_MEMBERSHIPS, 64)
    assert not struct.unpack_from("=I", groups)[0] & mask
    print("RDXNU_ROUTE_PACKETINFO_PASS", flush=True)
