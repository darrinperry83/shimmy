#!/usr/bin/env python3
"""Check the IPv4 UDP options needed by stock networkd lease renewal."""
import errno
import socket

SO_PRIORITY = 12
IP_FREEBIND = 15
UNASSIGNED = '192.0.2.99'


def check_local_only(sock):
    try:
        sock.bind((UNASSIGNED, 0))
    except OSError as error:
        assert error.errno == errno.EADDRNOTAVAIL, error
    else:
        raise AssertionError('a socket without IP_FREEBIND accepted an unassigned address')


def main():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as renewing, socket.socket(
            socket.AF_INET, socket.SOCK_DGRAM) as ordinary:
        assert renewing.getsockopt(socket.SOL_SOCKET, SO_PRIORITY) == 0
        renewing.setsockopt(socket.SOL_SOCKET, SO_PRIORITY, 6)
        assert renewing.getsockopt(socket.SOL_SOCKET, SO_PRIORITY) == 6
        renewing.setsockopt(socket.IPPROTO_IP, socket.IP_TOS, 16)
        assert renewing.getsockopt(socket.IPPROTO_IP, socket.IP_TOS) == 16
        assert renewing.getsockopt(socket.IPPROTO_IP, IP_FREEBIND) == 0
        renewing.setsockopt(socket.IPPROTO_IP, IP_FREEBIND, b'\x01')
        assert renewing.getsockopt(socket.IPPROTO_IP, IP_FREEBIND) == 1
        check_local_only(ordinary)
        renewing.setsockopt(socket.IPPROTO_IP, IP_FREEBIND, 0)
        check_local_only(renewing)
        renewing.setsockopt(socket.IPPROTO_IP, IP_FREEBIND, 1)
        renewing.bind((UNASSIGNED, 0))
        assert renewing.getsockname()[0] == UNASSIGNED
        assert renewing.getsockname()[1] > 0
    print('RDXNU_DHCP_SOCKET_OPTIONS_PASS', flush=True)


if __name__ == '__main__':
    main()
