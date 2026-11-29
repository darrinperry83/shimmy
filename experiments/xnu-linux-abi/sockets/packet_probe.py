#!/usr/bin/env python3
"""Exercise native Ethernet delivery between two assigned interfaces."""
import argparse
import errno
from pathlib import Path
import socket
import struct

from netlink_setup_probe import attach

ETHERTYPE = 0x88B5  # Local experimental EtherType
BROADCAST = bytes([255]) * 6
GOOD = b'RDXNU test frame'.ljust(80, b'.')
BAD = b'Discard this frame'.ljust(80, b'.')
SOL_PACKET, PACKET_AUXDATA = 263, 8


def packet(kind):
    return socket.socket(socket.AF_PACKET, kind, socket.htons(ETHERTYPE))


def send(interface, mac):
    address = (interface, ETHERTYPE, 0, 1, BROADCAST)
    with packet(socket.SOCK_DGRAM) as sock:
        assert sock.sendto(BAD, address) == len(BAD)
        assert sock.sendto(GOOD, address) == len(GOOD)
    with packet(socket.SOCK_RAW) as sock:
        frame = BROADCAST + mac + struct.pack('!H', ETHERTYPE) + GOOD
        assert sock.sendto(frame, address) == len(frame)
    print('RDXNU_PACKET_SEND_PASS', flush=True)


def receive(interface, other, mac, ready):
    with packet(socket.SOCK_DGRAM) as cooked, packet(socket.SOCK_RAW) as raw:
        for sock in (cooked, raw):
            sock.settimeout(5)
            sock.bind((interface, ETHERTYPE))
        cooked.setsockopt(socket.SOL_SOCKET, 62, socket.if_nametoindex(interface))
        cooked.setsockopt(SOL_PACKET, PACKET_AUXDATA, 1)
        cooked.setsockopt(socket.SOL_SOCKET, 29, 1)
        try:
            cooked.bind((other, ETHERTYPE))
        except PermissionError as error:
            assert error.errno == errno.EPERM
        else:
            raise AssertionError('a packet socket was allowed to bind to the peer interface')
        first_word = struct.unpack('!I', GOOD[:4])[0]
        attach(cooked, [(0x20, 0, 0, 0), (0x15, 0, 1, first_word),
                        (0x06, 0, 0, 0xffffffff), (0x06, 0, 0, 0)])
        ready.touch(exist_ok=False)

        payload, controls, flags, source = cooked.recvmsg(512, 128)
        assert payload == GOOD and flags == 0, (payload, flags)
        assert source == (interface, ETHERTYPE, 1, 1, mac), source
        control = {(level, kind): data for level, kind, data in controls}
        timestamp = struct.unpack('=qq', control[socket.SOL_SOCKET, 29])
        assert timestamp[0] > 0 and 0 <= timestamp[1] < 1_000_000, timestamp
        status, length, snaplen, *rest = struct.unpack('=IIIHHHH', control[SOL_PACKET, PACKET_AUXDATA])
        assert status & 1 and (length, snaplen, rest) == (len(GOOD), len(GOOD), [0, 0, 0, 0])
        frames = [raw.recvfrom(512)[0] for _ in range(3)]
        header = BROADCAST + mac + struct.pack('!H', ETHERTYPE)
        assert frames == [header+BAD, header+GOOD, header+GOOD], frames
    print('RDXNU_PACKET_RECEIVE_PASS', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('send', 'receive', 'unassigned'))
    parser.add_argument('interface')
    parser.add_argument('other')
    parser.add_argument('mac')
    parser.add_argument('ready', type=Path)
    args = parser.parse_args()
    mac = bytes.fromhex(args.mac.replace(':', ''))
    if args.mode == 'send':
        send(args.interface, mac)
    elif args.mode == 'receive':
        receive(args.interface, args.other, mac, args.ready)
    else:
        try:
            with packet(socket.SOCK_DGRAM):
                raise AssertionError('an unassigned domain created a packet socket')
        except PermissionError as error:
            assert error.errno == errno.EPERM
        print('RDXNU_PACKET_UNASSIGNED_PASS', flush=True)


if __name__ == '__main__':
    main()
