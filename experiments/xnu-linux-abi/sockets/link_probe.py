"""Check single-interface rtnetlink replies and outgoing socket scope."""

import errno
import socket
import struct
import sys

HEADER = struct.Struct("=IHHII")
LINK = struct.Struct("=BBHiII")
SO_BINDTOIFINDEX = 62


def getlink(name=None, index=0, alternate=False, ack=False):
    flags = 5 if ack else 1
    payload = LINK.pack(0, 0, 0, index, 0, 0)
    if name:
        value = name.encode() + bytes(1)
        size = 4 + len(value)
        payload += struct.pack("=HH", size, 53 if alternate else 3)
        payload += value + bytes(-size % 4)
    request = HEADER.pack(HEADER.size + len(payload), 18, flags, 24, 0) + payload

    with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as route:
        route.settimeout(3)
        route.bind((0, 0))
        route.sendto(request, (0, 0))
        return receive_link(route, ack)


def receive_link(route, ack):
    link_index = None
    while True:
        reply, sender = route.recvfrom(65535)
        size, kind, flags, sequence, _ = HEADER.unpack_from(reply)
        assert sender == (0, 0) and sequence == 24 and size == len(reply)
        if kind == 2:
            status = struct.unpack_from("=i", reply, HEADER.size)[0]
            if status < 0:
                raise OSError(-status, "RTM_GETLINK")
            assert ack and flags & 0x100 and link_index is not None
            return link_index
        assert kind == 16 and flags == 0 and link_index is None
        link_index = LINK.unpack_from(reply, HEADER.size)[3]
        if not ack:
            return link_index


def check_unicast_scope(index):
    value = struct.pack("!I", index)
    for family, level, option in ((socket.AF_INET, 0, 50), (socket.AF_INET6, 41, 76)):
        with socket.socket(family, socket.SOCK_DGRAM) as sock:
            sock.setsockopt(level, option, value)
            assert sock.getsockopt(level, option, 4) == value
            assert sock.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == 0
            sock.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, index)
            assert sock.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == index
            assert sock.getsockopt(level, option, 4) == value
            sock.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, 0)
            assert sock.getsockopt(level, option, 4) == value
            sock.setsockopt(level, option, bytes(4))
            assert sock.getsockopt(level, option, 4) == bytes(4)


if __name__ == "__main__":
    name = sys.argv[1]
    index = socket.if_nametoindex(name)
    assert socket.if_indextoname(index) == name
    assert getlink(name=name, ack=True) == index
    assert getlink(index=index) == index
    for query in ({"name": "rdxnu-missing"}, {"name": "rdxnu-missing", "alternate": True},
                  {"index": 0x7fffffff}):
        try:
            getlink(**query)
        except OSError as error:
            assert error.errno == errno.ENODEV
        else:
            raise AssertionError("Unexpected interface")
    check_unicast_scope(index)
    print("RDXNU_LINK_LOOKUP_AND_SCOPE_PASS")
