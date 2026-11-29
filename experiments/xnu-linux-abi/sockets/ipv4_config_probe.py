#!/usr/bin/env python3
"""Mutate a disposable IPv4 interface and its routes over Linux rtnetlink."""
import argparse
import errno
import ipaddress
import socket
import struct
import time

from netlink_setup_probe import NLMSG_ERROR, attribute, attributes, bind, messages, receive, send

RTM_NEWADDR, RTM_DELADDR, RTM_NEWROUTE, RTM_DELROUTE = 20, 21, 24, 25
REQUEST_ACK, CREATE_EXCLUSIVE, CREATE_REPLACE = 5, 0x600, 0x500
CREATE_APPEND = 0xC00
REPLACE = 0x100
IPV4_ADDRESS_GROUP_MASK = 1 << 4
LOCAL = ipaddress.IPv4Address('192.0.2.66').packed
GATEWAY = ipaddress.IPv4Address('192.0.2.65').packed
BROADCAST = ipaddress.IPv4Address('192.0.2.255').packed


def address(index):
    return (struct.pack('=BBBBI', socket.AF_INET, 24, 0, 0, index)
            + attribute(2, LOCAL) + attribute(1, LOCAL) + attribute(4, BROADCAST)
            + attribute(8, struct.pack('=I', 0x200))
            + attribute(6, struct.pack('=4I', 300, 300, 0, 0))
            + attribute(9, struct.pack('=I', 1024)))


def route(index, direct):
    return (struct.pack('=BBBBBBBBI', socket.AF_INET, 32 if direct else 0,
                        0, 0, 254, 16, 253 if direct else 0, 1, 0)
            + attribute(1 if direct else 5, GATEWAY)
            + attribute(4, struct.pack('=I', index))
            + attribute(7, LOCAL) + attribute(6, struct.pack('=I', 1024))
            + attribute(20, bytes(1)) + attribute(23, struct.pack('=I', 300)))


def check(sock, sequence, kind, payload, flags, expected=0):
    send(sock, kind, sequence, payload, REQUEST_ACK | flags)
    (response, _, seq, port, body), = receive(sock)
    assert (response, seq) == (NLMSG_ERROR, sequence)
    assert port == sock.getsockname()[0]
    reported = -struct.unpack_from('=i', body)[0]
    assert reported == expected, (sequence, reported, expected, errno.errorcode.get(reported))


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
    parser.add_argument('mode', choices=('unassigned', 'install', 'remove'))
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
            check(sock, 5, RTM_NEWROUTE, route(interface, True), CREATE_APPEND)
            check(sock, 6, RTM_NEWROUTE, route(interface, False), CREATE_APPEND)
            check(sock, 7, RTM_NEWROUTE, route(interface, False), CREATE_REPLACE)
        else:
            check(sock, 1, RTM_DELROUTE, route(interface, False), 0)
            check(sock, 2, RTM_DELROUTE, route(interface, True), 0)
            check(sock, 3, RTM_DELADDR, address(interface), 0)
            check_address_event(events, interface, RTM_DELADDR)
    print('RDXNU_IPV4_CONFIG_PASS', args.mode, flush=True)


if __name__ == '__main__':
    main()
