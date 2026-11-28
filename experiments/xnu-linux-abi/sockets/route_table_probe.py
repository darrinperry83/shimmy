"""Check that rtnetlink and stock ip expose the native IPv4 default route."""

import argparse
import ipaddress
import json
import socket
import struct
import subprocess


HEADER = struct.Struct("=IHHII")
ROUTE = struct.Struct("=8BI")


def attributes(payload):
    offset = 0
    while offset < len(payload):
        length, kind = struct.unpack_from("=HH", payload, offset)
        assert 4 <= length <= len(payload) - offset
        yield kind, payload[offset + 4:offset + length]
        offset += (length + 3) & ~3


def dump(family, payload, sequence):
    with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as endpoint:
        endpoint.settimeout(4)
        endpoint.bind((0, 0))
        port, _ = endpoint.getsockname()
        endpoint.sendto(HEADER.pack(HEADER.size + len(payload), 26, 0x301, sequence, 0)
                        + payload, (0, 0))
        while True:
            batch, _, flags, sender = endpoint.recvmsg(32768)
            assert sender == (0, 0) and not flags & socket.MSG_TRUNC
            offset = 0
            while offset < len(batch):
                length, kind, flags, echoed_sequence, echoed_port = HEADER.unpack_from(batch, offset)
                assert HEADER.size <= length <= len(batch) - offset
                assert (echoed_sequence, echoed_port) == (sequence, port)
                assert flags & 2 and not flags & 0x10
                message = batch[offset + HEADER.size:offset + length]
                if kind == 3:
                    assert struct.unpack_from("=i", message)[0] == 0
                    return
                assert kind == 24 and len(message) >= ROUTE.size
                addr_family, prefix, _, _, table, _, scope, route_type, _ = ROUTE.unpack_from(message)
                assert addr_family == family if family else addr_family in (2, 10)
                yield addr_family, prefix, table, scope, route_type, dict(attributes(message[ROUTE.size:]))
                offset += (length + 3) & ~3


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("gateway", type=ipaddress.IPv4Address)
    parser.add_argument("interface")
    args = parser.parse_args()
    index = socket.if_nametoindex(args.interface)
    requests = (
        (2, b"\x02"),
        (2, ROUTE.pack(2, 0, 0, 0, 0, 0, 0, 0, 0)),
        (0, bytes(ROUTE.size)),
    )
    for seq, (family, request) in enumerate(requests, 11):
        routes = list(dump(family, request, seq))
        assert any(addr_family == 2 and prefix == 0 and table == 254 and scope == 0 and route_type == 1
                   and attrs.get(5) == args.gateway.packed
                   and attrs.get(4) == struct.pack("=I", index)
                   for addr_family, prefix, table, scope, route_type, attrs in routes), routes

    ipv6 = list(dump(10, ROUTE.pack(10, 0, 0, 0, 0, 0, 0, 0, 0), 14))
    assert any(prefix == 128 and attrs.get(1) == ipaddress.IPv6Address("::1").packed
               for _, prefix, _, _, _, attrs in ipv6), ipv6
    routes = json.loads(subprocess.check_output(["ip", "-j", "-4", "route", "show", "table", "main"]))
    assert any(route.get("dst") == "default" and route.get("gateway") == str(args.gateway)
               and route.get("dev") == args.interface for route in routes), routes
    print("RDXNU_ROUTE_TABLE_PASS")


if __name__ == "__main__":
    main()
