#!/usr/bin/env python3
"""Exercise the rtnetlink subscriptions and Generic Netlink control used by networkd."""
import argparse
import ctypes
import errno
import socket
import struct

HEADER = struct.Struct('=IHHII')
ATTRIBUTE = struct.Struct('=HH')
SOL_NETLINK, ADD_MEMBERSHIP, DROP_MEMBERSHIP, LIST_MEMBERSHIPS = 270, 1, 2, 9
NETLINK_GET_STRICT_CHK = 12
SO_ATTACH_FILTER, SO_DETACH_FILTER = 26, 27
NLMSG_ERROR, NLMSG_DONE, RTM_NEWLINK, RTM_GETLINK = 2, 3, 16, 18
NLM_F_REQUEST, NLM_F_MULTI, NLM_F_ACK, NLM_F_DUMP = 1, 2, 4, 0x300
NLM_F_DUMP_FILTERED = 0x20
RTM_NEWADDR, RTM_GETADDR = 20, 22
NETLINK_GENERIC, GENL_ID_CTRL = 16, 16
GROUPS = (1, 4, 5, 9, 3, 7, 11, 8, 19, 32)


class Instruction(ctypes.Structure):
    _fields_ = [('code', ctypes.c_uint16), ('jt', ctypes.c_uint8),
                ('jf', ctypes.c_uint8), ('k', ctypes.c_uint32)]


class Filter(ctypes.Structure):
    _fields_ = [('length', ctypes.c_uint16), ('instructions', ctypes.POINTER(Instruction))]


def attach(sock, instructions):
    program = (Instruction * len(instructions))(*(Instruction(*insn) for insn in instructions))
    sock.setsockopt(socket.SOL_SOCKET, SO_ATTACH_FILTER, bytes(Filter(len(program), program)))


def messages(packet):
    offset = 0
    while offset < len(packet):
        length, kind, flags, sequence, port = HEADER.unpack_from(packet, offset)
        assert HEADER.size <= length <= len(packet) - offset
        yield kind, flags, sequence, port, packet[offset + HEADER.size:offset + length]
        offset += (length + 3) & ~3


def attributes(packet):
    offset = 0
    result = {}
    while offset < len(packet):
        length, kind = ATTRIBUTE.unpack_from(packet, offset)
        assert ATTRIBUTE.size <= length <= len(packet) - offset
        result[kind & 0x3fff] = packet[offset + ATTRIBUTE.size:offset + length]
        offset += (length + 3) & ~3
    return result


def attribute(kind, payload):
    data = ATTRIBUTE.pack(len(payload) + ATTRIBUTE.size, kind) + payload
    return data + bytes(-len(data) % 4)


def send(sock, kind, sequence, body, flags=NLM_F_REQUEST | NLM_F_ACK):
    data = HEADER.pack(HEADER.size + len(body), kind, flags, sequence, 0) + body
    assert sock.sendto(data, (0, 0)) == len(data)


def receive(sock):
    packet, sender = sock.recvfrom(8192)
    assert sender == (0, 0), sender
    return messages(packet)


def bind(protocol):
    sock = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, protocol)
    sock.bind((0, 0))
    sock.settimeout(2)
    return sock


def check_route(ifname):
    with bind(socket.NETLINK_ROUTE) as sock:
        for group in GROUPS:
            sock.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, struct.pack('=I', group))
        # Avoid unrelated interface traffic during the receive filter checks.
        mask = struct.unpack_from('=I', sock.getsockopt(SOL_NETLINK, LIST_MEMBERSHIPS, 16))[0]
        assert mask == sum(1 << (group - 1) for group in GROUPS), hex(mask)
        for group in GROUPS:
            sock.setsockopt(SOL_NETLINK, DROP_MEMBERSHIP, struct.pack('=I', group))
        # Stock networkd's length, multipart, type, and neighbor-state tests.
        attach(sock, [
            (0x80, 0, 0, 0), (0x35, 1, 0, 16), (0x06, 0, 0, 0),
            (0x28, 0, 0, 6), (0x45, 0, 1, socket.htons(2)), (0x06, 0, 0, 0xffffffff),
            (0x28, 0, 0, 4), (0x15, 2, 0, socket.htons(28)), (0x15, 1, 0, socket.htons(29)),
            (0x06, 0, 0, 0xffffffff), (0x80, 0, 0, 0), (0x35, 1, 0, 28),
            (0x06, 0, 0, 0), (0x28, 0, 0, 24), (0x45, 1, 0, socket.htons(0x80)),
            (0x06, 0, 0, 0), (0x06, 0, 0, 0xffffffff),
        ])
        request = struct.pack('=BBHiII', 0, 0, 0, socket.if_nametoindex(ifname), 0, 0)
        send(sock, RTM_GETLINK, 1, request)
        assert [msg[0] for msg in receive(sock)] == [RTM_NEWLINK]
        assert [msg[0] for msg in receive(sock)] == [NLMSG_ERROR]

        # With a filter that drops only ACKs, a subsequent unfiltered query
        # must start with its own reply and have no leftover ACK.
        attach(sock, [(0x28, 0, 0, 4), (0x15, 0, 1, socket.htons(NLMSG_ERROR)),
                      (0x06, 0, 0, 0), (0x06, 0, 0, 0xffffffff)])
        send(sock, RTM_GETLINK, 2, request)
        assert [(kind, seq) for kind, _, seq, _, _ in receive(sock)] == [(RTM_NEWLINK, 2)]
        sock.setsockopt(socket.SOL_SOCKET, SO_DETACH_FILTER, 0)
        send(sock, RTM_GETLINK, 3, request)
        assert [(kind, seq) for kind, _, seq, _, _ in receive(sock)] == [(RTM_NEWLINK, 3)]
        assert [(kind, seq) for kind, _, seq, _, _ in receive(sock)] == [(NLMSG_ERROR, 3)]


def check_generic():
    get_family = bytes([3, 1, 0, 0])
    with bind(NETLINK_GENERIC) as sock:
        sock.setsockopt(SOL_NETLINK, 3, 1)  # NETLINK_PKTINFO
        for sequence, selector in enumerate((attribute(2, b'nlctrl\0'),
                                               attribute(1, struct.pack('=H', 16))), start=1):
            send(sock, GENL_ID_CTRL, sequence, get_family + selector)
            (kind, flags, seq, port, payload), = receive(sock)
            assert (kind, flags, seq) == (GENL_ID_CTRL, 0, sequence)
            assert port == sock.getsockname()[0] and payload[:4] == bytes([1, 2, 0, 0])
            family = attributes(payload[4:])
            assert family[1] == struct.pack('=H', 16) and family[2] == b'nlctrl\0'
            groups = [attributes(group) for group in attributes(family[7]).values()]
            assert {1: b'notify\0', 2: struct.pack('=I', 16)} in groups
            sock.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, struct.pack('=I', 16))
            (kind, _, seq, _, payload), = receive(sock)
            assert (kind, seq) == (NLMSG_ERROR, sequence) and payload[:4] == bytes(4)
        send(sock, GENL_ID_CTRL, 3, get_family + attribute(2, b'rdxnu-absent\0'))
        (kind, _, seq, _, payload), = receive(sock)
        assert (kind, seq) == (NLMSG_ERROR, 3)
        assert struct.unpack_from('=i', payload)[0] == -errno.ENOENT
        send(sock, GENL_ID_CTRL, 4, get_family, NLM_F_REQUEST | NLM_F_DUMP)
        names = []
        while True:
            done = False
            for kind, flags, seq, _, payload in receive(sock):
                assert seq == 4 and flags & NLM_F_MULTI
                if kind == NLMSG_DONE:
                    assert payload[:4] == bytes(4)
                    done = True
                else:
                    assert kind == GENL_ID_CTRL
                    names.append(attributes(payload[4:])[2])
            if done:
                break
        assert b'nlctrl\0' in names


def address_dump(sock, sequence, family, index, filtered, error=0):
    request = struct.pack('=BBBBI', family, 0, 0, 0, index)
    send(sock, RTM_GETADDR, sequence, request, NLM_F_REQUEST | NLM_F_DUMP)
    addresses = []
    while True:
        for kind, flags, seq, _, payload in receive(sock):
            assert seq == sequence and flags & NLM_F_MULTI
            assert bool(flags & NLM_F_DUMP_FILTERED) == filtered
            if kind == NLMSG_DONE:
                assert struct.unpack_from('=i', payload)[0] == -error
                return addresses
            assert kind == RTM_NEWADDR
            item_family, _, _, _, interface = struct.unpack_from('=BBBBI', payload)
            addresses.append((item_family, interface))


def check_address_filters(ifname):
    index = socket.if_nametoindex(ifname)
    with bind(socket.NETLINK_ROUTE) as sock:
        assert sock.getsockopt(SOL_NETLINK, NETLINK_GET_STRICT_CHK) == 0
        sock.setsockopt(SOL_NETLINK, NETLINK_GET_STRICT_CHK, 1)
        assert sock.getsockopt(SOL_NETLINK, NETLINK_GET_STRICT_CHK) == 1
        for sequence, family in enumerate((socket.AF_INET, socket.AF_INET6), start=1):
            link = struct.pack('=BBHiII', family, 0, 0, index, 0, 0)
            send(sock, RTM_GETLINK, sequence, link, NLM_F_REQUEST)
            (kind, _, seq, _, payload), = receive(sock)
            assert (kind, seq) == (RTM_NEWLINK, sequence)
            assert struct.unpack_from('=I', payload, 4)[0] == index
            entries = address_dump(sock, sequence + 2, family, index, filtered=True)
            assert entries and set(entries) == {(family, index)}
        assert not address_dump(sock, 5, socket.AF_INET, 0x7fffffff, filtered=True, error=errno.ENODEV)
        sock.setsockopt(SOL_NETLINK, NETLINK_GET_STRICT_CHK, 0)
        assert (socket.AF_INET, index) in address_dump(
            sock, 6, socket.AF_INET, 0x7fffffff, filtered=False)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('loopback', help='loopback name visible to the kernel under test')
    loopback = cli.parse_args().loopback
    check_route(loopback)
    check_address_filters(loopback)
    check_generic()
    print('RDXNU_NETLINK_SETUP_PASS')
