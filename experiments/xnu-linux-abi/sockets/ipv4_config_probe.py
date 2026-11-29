#!/usr/bin/env python3
"""Mutate a disposable IPv4 interface and its routes over Linux rtnetlink."""
import argparse
import errno
import ipaddress
import socket
import struct

from netlink_setup_probe import NLMSG_ERROR, attribute, bind, receive, send

RTM_NEWADDR, RTM_DELADDR, RTM_NEWROUTE, RTM_DELROUTE = 20, 21, 24, 25
REQUEST_ACK, CREATE_EXCLUSIVE, CREATE_REPLACE = 5, 0x600, 0x500
CREATE_APPEND = 0xC00
REPLACE = 0x100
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('unassigned', 'install', 'remove'))
    parser.add_argument('interface')
    parser.add_argument('peer')
    args = parser.parse_args()
    interface = socket.if_nametoindex(args.interface)
    peer = socket.if_nametoindex(args.peer)
    with bind(socket.NETLINK_ROUTE) as sock:
        if args.mode == 'unassigned':
            check(sock, 1, RTM_NEWADDR, address(interface), CREATE_EXCLUSIVE, errno.EPERM)
            check(sock, 2, RTM_NEWROUTE, route(interface, False), CREATE_REPLACE, errno.EPERM)
        elif args.mode == 'install':
            check(sock, 1, RTM_NEWADDR, address(peer), CREATE_REPLACE, errno.EPERM)
            check(sock, 2, RTM_NEWROUTE, route(peer, False), CREATE_REPLACE, errno.EPERM)
            check(sock, 3, RTM_NEWADDR, address(interface), REPLACE)
            check(sock, 4, RTM_NEWADDR, address(interface), CREATE_EXCLUSIVE, errno.EEXIST)
            check(sock, 5, RTM_NEWROUTE, route(interface, True), CREATE_APPEND)
            check(sock, 6, RTM_NEWROUTE, route(interface, False), CREATE_APPEND)
            check(sock, 7, RTM_NEWROUTE, route(interface, False), CREATE_REPLACE)
        else:
            check(sock, 1, RTM_DELROUTE, route(interface, False), 0)
            check(sock, 2, RTM_DELROUTE, route(interface, True), 0)
            check(sock, 3, RTM_DELADDR, address(interface), 0)
    print('RDXNU_IPV4_CONFIG_PASS', args.mode, flush=True)


if __name__ == '__main__':
    main()
