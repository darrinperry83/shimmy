#!/usr/bin/env python3
"""Exercise rtnetlink in a disposable domain with isolated native interfaces."""
import argparse
import ctypes
import errno
from pathlib import Path
import socket
import struct
import time

HEADER = struct.Struct('=IHHII')
LINK = struct.Struct('=BBHiII')
RTM_NEWLINK, RTM_SETLINK = 16, 19
NLMSG_ERROR, NLM_F_REQUEST, NLM_F_ACK, NLM_F_CAPPED = 2, 1, 4, 0x100
IFF_UP, CAP_NET_ADMIN = 1, 12


class CapHeader(ctypes.Structure):
    _fields_ = [('version', ctypes.c_uint32), ('pid', ctypes.c_int)]


class CapData(ctypes.Structure):
    _fields_ = [('effective', ctypes.c_uint32), ('permitted', ctypes.c_uint32),
                ('inheritable', ctypes.c_uint32)]


def drop_effective_capability():
    libc = ctypes.CDLL(None, use_errno=True)
    header = CapHeader(0x20080522, 0)
    data = (CapData * 2)()
    assert libc.capget(ctypes.byref(header), data) == 0, ctypes.get_errno()
    data[0].effective &= ~(1 << CAP_NET_ADMIN)
    assert libc.capset(ctypes.byref(header), data) == 0, ctypes.get_errno()


def messages(packet):
    offset = 0
    while offset + HEADER.size <= len(packet):
        length, kind, flags, sequence, port = HEADER.unpack_from(packet, offset)
        assert HEADER.size <= length <= len(packet) - offset
        yield kind, flags, sequence, port, packet[offset + HEADER.size:offset + length]
        offset += (length + 3) & ~3


def setlink(sock, index, sequence, state, expected=0, *, kind=RTM_SETLINK, change=IFF_UP):
    request = HEADER.pack(HEADER.size + LINK.size, kind, NLM_F_REQUEST | NLM_F_ACK,
                          sequence, 0) + LINK.pack(0, 0, 0, index, state, change)
    assert sock.sendto(request, (0, 0)) == len(request)
    packet, sender = sock.recvfrom(4096)
    assert sender == (0, 0), sender
    (kind, flags, seq, port, body), = messages(packet)
    assert kind == NLMSG_ERROR and seq == sequence and port == sock.getsockname()[0]
    assert struct.unpack_from('=i', body)[0] == -expected, (expected, body.hex())
    assert flags == (0 if expected else NLM_F_CAPPED), flags
    assert body[4:] == (request if expected else request[:HEADER.size])


def expect_event(sock, index, state):
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        sock.settimeout(max(0.01, deadline - time.monotonic()))
        packet, sender = sock.recvfrom(8192)
        assert sender == (0, 1), sender
        for kind, _, _, _, body in messages(packet):
            if kind == RTM_NEWLINK:
                _, _, _, event_index, flags, _ = LINK.unpack_from(body)
                if event_index == index and flags & IFF_UP == state:
                    return
    raise AssertionError(f'no link notification for {index=} {state=}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target')
    parser.add_argument('other')
    parser.add_argument('mode', choices=('unassigned', 'assigned', 'hold-up', 'detached'))
    args = parser.parse_args()
    index = socket.if_nametoindex(args.target)
    other = socket.if_nametoindex(args.other)
    with (socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as command,
          socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as listener):
        command.settimeout(3)
        listener.bind((0, 1))
        if args.mode == 'unassigned':
            setlink(command, index, 1, IFF_UP, errno.EPERM)
        elif args.mode == 'detached':
            # The native supervisor replaces the interface between the two markers.
            ready = Path('/root/rdxnu-link-ready')
            replaced = Path('/root/rdxnu-link-replaced')
            ready.touch(exist_ok=False)
            deadline = time.monotonic() + 15
            while not replaced.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            assert replaced.exists(), 'native interface was not replaced'
            setlink(command, socket.if_nametoindex(args.target), 1, IFF_UP, errno.ENODEV)
        else:
            setlink(command, other, 1, IFF_UP, errno.EPERM)
            setlink(command, index, 2, 0, errno.EOPNOTSUPP, change=2)
            setlink(command, index, 3, IFF_UP)
            expect_event(listener, index, IFF_UP)
            if args.mode == 'assigned':
                setlink(command, index, 4, 0, kind=RTM_NEWLINK)
                expect_event(listener, index, 0)
                drop_effective_capability()
                setlink(command, index, 5, IFF_UP, errno.EPERM)
    print('RDXNU_LINK_ADMIN_PASS', args.mode, flush=True)


if __name__ == '__main__':
    main()
