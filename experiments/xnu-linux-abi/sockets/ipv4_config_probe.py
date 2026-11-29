#!/usr/bin/env python3
"""Mutate a disposable IPv4 interface and its routes over Linux rtnetlink."""
import argparse
import errno
import ipaddress
import socket
import struct
import time

from netlink_setup_probe import (
    ADD_MEMBERSHIP, DROP_MEMBERSHIP, NLMSG_ERROR, SOL_NETLINK,
    attribute, attributes, bind, messages, receive, send,
)
from native_topology_probe import neighbors

RTM_NEWADDR, RTM_DELADDR, RTM_NEWROUTE, RTM_DELROUTE = 20, 21, 24, 25
RTM_SETLINK = 19
IFF_UP = 1
REQUEST_ACK, CREATE_EXCLUSIVE, CREATE_REPLACE = 5, 0x600, 0x500
CREATE_APPEND = 0xC00
REPLACE = 0x100
IPV4_ADDRESS_GROUP_MASK = 1 << 4
IPV4_ROUTE_GROUP = 7
IPV4_ROUTE_MEMBERSHIP = struct.pack('=I', IPV4_ROUTE_GROUP)
METRIC = 1024
LOCAL = ipaddress.IPv4Address('192.0.2.66').packed
GATEWAY = ipaddress.IPv4Address('192.0.2.65').packed
BROADCAST = ipaddress.IPv4Address('192.0.2.255').packed
SO_BINDTOIFINDEX = 62
NUD_INCOMPLETE, NUD_STALE = 1, 4


def address(index):
    return (struct.pack('=BBBBI', socket.AF_INET, 24, 0, 0, index)
            + attribute(2, LOCAL) + attribute(1, LOCAL) + attribute(4, BROADCAST)
            + attribute(8, struct.pack('=I', 0x200))
            + attribute(6, struct.pack('=4I', 300, 300, 0, 0))
            + attribute(9, struct.pack('=I', 1024)))


def route(index, direct, metric=METRIC):
    return (struct.pack('=BBBBBBBBI', socket.AF_INET, 32 if direct else 0,
                        0, 0, 254, 16, 253 if direct else 0, 1, 0)
            + attribute(1 if direct else 5, GATEWAY)
            + attribute(4, struct.pack('=I', index))
            + attribute(7, LOCAL) + attribute(6, struct.pack('=I', metric))
            + attribute(20, bytes(1)) + attribute(23, struct.pack('=I', 300)))


def check(sock, sequence, kind, payload, flags, expected=0, route_event=None):
    send(sock, kind, sequence, payload, REQUEST_ACK | flags)
    if route_event is None:
        (response, _, seq, port, body), = receive(sock)
    else:
        observed = False
        for _ in range(32):
            packet, sender = sock.recvfrom(8192)
            (response, _, seq, port, body), = messages(packet)
            if sender == (0, 0):
                break
            assert sender == (0, 1 << (IPV4_ROUTE_GROUP - 1)), sender
            if response == kind and check_route_fields(body, *route_event):
                assert (seq, port) == (0, 0)
                observed = True
        assert observed, 'route notification must arrive before the mutation ACK'
    assert (response, seq) == (NLMSG_ERROR, sequence)
    assert port == sock.getsockname()[0]
    reported = -struct.unpack_from('=i', body)[0]
    assert reported == expected, (sequence, reported, expected, errno.errorcode.get(reported))


def check_route_fields(body, index, direct, metric):
    family, prefix, _, _, table, protocol, scope, kind, _ = struct.unpack_from('=BBBBBBBBI', body)
    fields = attributes(body[12:])
    if (family, prefix, fields.get(4), fields.get(1 if direct else 5)) != (
            socket.AF_INET, 32 if direct else 0, struct.pack('=I', index), GATEWAY):
        return False
    assert (table, protocol, scope, kind) == (254, 16, 253 if direct else 0, 1)
    assert fields.get(6) == struct.pack('=I', metric)
    assert fields.get(7) == LOCAL
    return True


def check_route_dump(sock, index):
    send(sock, 26, 8, struct.pack('=BBBBBBBBI', socket.AF_INET, *([0] * 8)), 0x301)
    expected = {True: METRIC, False: METRIC * 2}
    while True:
        for kind, _, sequence, _, body in receive(sock):
            assert sequence == 8
            if kind == 3:
                assert not expected, expected
                return
            assert kind == RTM_NEWROUTE
            for direct, metric in tuple(expected.items()):
                if check_route_fields(body, index, direct, metric):
                    del expected[direct]


def gateway_neighbor(sock, index):
    matches = [(state, mac) for _, state, address, mac in
               neighbors(sock, socket.AF_INET, index, 10) if address.packed == GATEWAY]
    assert len(matches) == 1, matches
    return matches[0]


def check_resolved_gateway(sock, index):
    assert gateway_neighbor(sock, index) == (NUD_INCOMPLETE, None)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as traffic:
        traffic.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, index)
        traffic.bind((socket.inet_ntoa(LOCAL), 0))
        traffic.sendto(b'rdxnu native ARP probe', ('198.51.100.9', 47043))
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        resolved = gateway_neighbor(sock, index)
        if resolved[0] == NUD_STALE:
            break
        time.sleep(0.05)
    else:
        raise AssertionError('XNU did not learn the gateway neighbor')
    with bind(socket.NETLINK_ROUTE) as events:
        events.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, IPV4_ROUTE_MEMBERSHIP)
        check(events, 1, RTM_NEWROUTE, route(index, True), CREATE_REPLACE,
              route_event=(index, True, METRIC))
    assert gateway_neighbor(sock, index) == resolved
    check_route_dump(sock, index)


def check_link_down(sock, index):
    sequence = 1
    payload = struct.pack('=BBHIII', socket.AF_UNSPEC, 0, 0, index, 0, IFF_UP)
    send(sock, RTM_SETLINK, sequence, payload, REQUEST_ACK)
    pending = {True: METRIC, False: METRIC * 2}
    for _ in range(32):
        packet, sender = sock.recvfrom(8192)
        (kind, _, seq, port, body), = messages(packet)
        if sender == (0, 0):
            assert (kind, seq, port) == (NLMSG_ERROR, sequence, sock.getsockname()[0])
            assert struct.unpack_from('=i', body)[0] == 0
            assert not pending, pending
            return
        assert sender == (0, 1 << (IPV4_ROUTE_GROUP - 1))
        if kind != RTM_DELROUTE:
            continue
        for direct, metric in tuple(pending.items()):
            if check_route_fields(body, index, direct, metric):
                del pending[direct]
    raise AssertionError('missing administrative link-down acknowledgement')


def check_address_event(sock, index, expected_kind):
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        sock.settimeout(max(0.01, deadline - time.monotonic()))
        packet, sender = sock.recvfrom(8192)
        assert sender == (0, IPV4_ADDRESS_GROUP_MASK), sender
        for kind, _, sequence, port, body in messages(packet):
            family, prefix, _, _, interface = struct.unpack_from('=BBBBI', body)
            if (family, interface) != (socket.AF_INET, index):
                continue
            fields = attributes(body[8:])
            if fields.get(2) != LOCAL:
                continue
            assert (kind, sequence, port, prefix) == (expected_kind, 0, 0, 24)
            assert fields.get(4) == BROADCAST, fields
            return
    raise AssertionError(f'IPv4 address event {expected_kind} missing for index {index}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('unassigned', 'install', 'resolve', 'down', 'remove'))
    parser.add_argument('interface')
    parser.add_argument('peer')
    args = parser.parse_args()
    interface = socket.if_nametoindex(args.interface)
    peer = socket.if_nametoindex(args.peer)
    with bind(socket.NETLINK_ROUTE) as sock, socket.socket(
            socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as events:
        events.bind((0, IPV4_ADDRESS_GROUP_MASK))
        if args.mode == 'unassigned':
            check(sock, 1, RTM_NEWADDR, address(interface), CREATE_EXCLUSIVE, errno.EPERM)
            check(sock, 2, RTM_NEWROUTE, route(interface, False), CREATE_REPLACE, errno.EPERM)
        elif args.mode == 'install':
            check(sock, 1, RTM_NEWADDR, address(peer), CREATE_REPLACE, errno.EPERM)
            check(sock, 2, RTM_NEWROUTE, route(peer, False), CREATE_REPLACE, errno.EPERM)
            check(sock, 3, RTM_NEWADDR, address(interface), REPLACE)
            check_address_event(events, interface, RTM_NEWADDR)
            check(sock, 4, RTM_NEWADDR, address(interface), CREATE_EXCLUSIVE, errno.EEXIST)
            sock.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, IPV4_ROUTE_MEMBERSHIP)
            check(sock, 5, RTM_NEWROUTE, route(interface, True), CREATE_APPEND,
                  route_event=(interface, True, METRIC))
            check(sock, 6, RTM_NEWROUTE, route(interface, False), CREATE_APPEND,
                  route_event=(interface, False, METRIC))
            check(sock, 7, RTM_NEWROUTE, route(interface, False, METRIC * 2), CREATE_REPLACE,
                  route_event=(interface, False, METRIC * 2))
            sock.setsockopt(SOL_NETLINK, DROP_MEMBERSHIP, IPV4_ROUTE_MEMBERSHIP)
            with bind(socket.NETLINK_ROUTE) as snapshot:
                check_route_dump(snapshot, interface)
        elif args.mode == 'resolve':
            check_resolved_gateway(sock, interface)
        elif args.mode == 'down':
            sock.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, IPV4_ROUTE_MEMBERSHIP)
            check_link_down(sock, interface)
            check(sock, 2, RTM_DELROUTE, route(interface, False, METRIC * 2), 0, errno.ESRCH)
            check(sock, 3, RTM_DELROUTE, route(interface, True), 0, errno.ESRCH)
            check(sock, 4, RTM_NEWROUTE, route(interface, True), CREATE_APPEND, errno.ENETDOWN)
            check(sock, 5, RTM_NEWROUTE, route(interface, False), CREATE_REPLACE, errno.ENETDOWN)
        else:
            sock.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, IPV4_ROUTE_MEMBERSHIP)
            check(sock, 1, RTM_DELROUTE, route(interface, False, METRIC * 2), 0,
                  route_event=(interface, False, METRIC * 2))
            check(sock, 2, RTM_DELROUTE, route(interface, True), 0,
                  route_event=(interface, True, METRIC))
            check(sock, 3, RTM_DELADDR, address(interface), 0)
            check_address_event(events, interface, RTM_DELADDR)
    print('RDXNU_IPV4_CONFIG_PASS', args.mode, flush=True)


if __name__ == '__main__':
    main()
