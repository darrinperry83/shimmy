#!/usr/bin/env python3
"""Compare the Linux topology view with a fixture configured by the host."""
import argparse
import ipaddress
import socket
import struct

from netlink_setup_probe import NLM_F_DUMP, NLM_F_REQUEST, NLMSG_DONE, NLMSG_ERROR
from netlink_setup_probe import attributes, bind, receive, send

LINK = struct.Struct('=BBHiII')
NEIGHBOR = struct.Struct('=BBHiHBB')
AF_BRIDGE = 7
RTM_NEWLINK, RTM_GETLINK, RTM_NEWNEIGH, RTM_GETNEIGH, RTM_GETNEXTHOP = 16, 18, 28, 30, 106


def dump(sock, kind, sequence, request):
    send(sock, kind, sequence, request, NLM_F_REQUEST | NLM_F_DUMP)
    done = False
    while not done:
        for response, flags, seq, _, payload in receive(sock):
            assert seq == sequence, seq
            if response == NLMSG_DONE:
                assert payload[:4] == bytes(4)
                done = True
            else:
                assert response != NLMSG_ERROR, payload.hex()
                assert flags & 2, flags
                yield response, payload


def links(sock, family, sequence):
    for response, payload in dump(sock, RTM_GETLINK, sequence, LINK.pack(family, 0, 0, 0, 0, 0)):
        assert response == RTM_NEWLINK, response
        family, _, hardware, index, _, _ = LINK.unpack_from(payload)
        attrs = attributes(payload[LINK.size:])
        yield family, hardware, index, attrs[3].rstrip(b'\0').decode(), attrs


def neighbors(sock, family, index, sequence):
    get = NEIGHBOR.pack(family, 0, 0, index, 0, 0, 0)
    for response, payload in dump(sock, RTM_GETNEIGH, sequence, get):
        assert response == RTM_NEWNEIGH, response
        _, _, _, ifindex, state, _, _ = NEIGHBOR.unpack_from(payload)
        attrs = attributes(payload[NEIGHBOR.size:])
        yield ifindex, state, ipaddress.ip_address(attrs[1]), attrs.get(2)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bridge')
    parser.add_argument('member')
    parser.add_argument('peer', type=ipaddress.IPv4Address)
    parser.add_argument('mac', help='MAC shown by the native neighbor lookup')
    parser.add_argument('--allow-redacted-mac', action='store_true')
    args = parser.parse_args()
    expected_mac = bytes.fromhex(args.mac.replace(':', ''))
    with bind(socket.NETLINK_ROUTE) as sock:
        all_links = {entry[3]: entry for entry in links(sock, 0, 1)}
        _, hardware, bridge, _, attrs = all_links[args.bridge]
        assert hardware == 1 and attributes(attrs[18])[1] == b'bridge\0'
        _, _, member, _, attrs = all_links[args.member]
        assert attrs[10] == struct.pack('=I', bridge)
        bridge_links = {entry[3]: entry for entry in links(sock, AF_BRIDGE, 2)}
        assert args.bridge not in bridge_links
        family, _, index, _, attrs = bridge_links[args.member]
        assert (family, index, attrs[10]) == (AF_BRIDGE, member, struct.pack('=I', bridge))

        matches = [entry for entry in neighbors(sock, 0, 0, 3) if entry[2] == args.peer]
        assert len(matches) == 1, matches
        ifindex, state, _, mac = matches[0]
        assert (ifindex, state) == (bridge, 128), matches
        assert mac == expected_mac or (mac is None and args.allow_redacted_mac), matches
        assert all(entry[2] != args.peer for entry in neighbors(sock, socket.AF_INET6, 0, 4))
        assert list(dump(sock, RTM_GETNEXTHOP, 5, bytes(8))) == []
        print(f'RDXNU_NATIVE_TOPOLOGY_PASS bridge={bridge} member={member} '
              f'neighbor={args.peer} link_layer_address_visible={mac is not None}')


if __name__ == '__main__':
    main()
