"""Check IPv4 and IPv6 route notifications and their multicast metadata."""

import argparse
import ipaddress
import socket
import struct
import time

from route_table_probe import HEADER, ROUTE, attributes, dump


SOL_NETLINK = 270
ADD_MEMBERSHIP = 1
DROP_MEMBERSHIP = 2
PKTINFO = 3
LIST_MEMBERSHIPS = 9
IPV4_ROUTES = 7
IPV6_ROUTES = 11


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipv4_interface")
    parser.add_argument("ipv6_interface")
    parser.add_argument("gateway", type=ipaddress.IPv4Address)
    parser.add_argument("replacement", type=ipaddress.IPv4Address)
    parser.add_argument("--linux-reference", action="store_true")
    args = parser.parse_args()
    ipv4 = socket.if_nametoindex(args.ipv4_interface)
    ipv6 = socket.if_nametoindex(args.ipv6_interface)
    dest4 = ipaddress.IPv4Address("192.0.2.77").packed
    dest6 = ipaddress.IPv6Address("2001:db8::77").packed
    expected = [
        (IPV4_ROUTES, 24, 2, 32, dest4, ipv4, args.gateway.packed),
        (IPV4_ROUTES, 24, 2, 32, dest4, ipv4, args.replacement.packed),
        (IPV4_ROUTES, 25, 2, 32, dest4, ipv4, args.replacement.packed),
        (IPV6_ROUTES, 24, 10, 128, dest6, ipv6, None),
        (IPV6_ROUTES, 25, 10, 128, dest6, ipv6, None),
    ]
    with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as endpoint:
        endpoint.bind((0, 0))
        endpoint.setsockopt(SOL_NETLINK, PKTINFO, 1)
        for group in (IPV4_ROUTES, IPV6_ROUTES):
            endpoint.setsockopt(SOL_NETLINK, ADD_MEMBERSHIP, group)
        membership_mask = (1 << (IPV4_ROUTES - 1)) | (1 << (IPV6_ROUTES - 1))
        memberships = endpoint.getsockopt(SOL_NETLINK, LIST_MEMBERSHIPS, 64)
        assert struct.unpack_from("=I", memberships)[0] & membership_mask == membership_mask
        print("RDXNU_ROUTE_EVENTS_SUBSCRIBED", flush=True)

        for index, wanted in enumerate(expected, 1):
            deadline = time.monotonic() + 8
            while True:
                remaining = deadline - time.monotonic()
                assert remaining > 0, wanted
                endpoint.settimeout(remaining)
                batch, control, flags, sender = endpoint.recvmsg(32768, 64)
                assert not flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)
                length, kind, _, sequence, port = HEADER.unpack_from(batch)
                if kind not in (24, 25):
                    continue
                family, prefix, _, _, table, _, _, route_type, _ = ROUTE.unpack_from(batch, HEADER.size)
                attrs = dict(attributes(batch[HEADER.size + ROUTE.size:length]))
                destination = attrs.get(1)
                if destination not in (dest4, dest6):
                    continue
                group_records = [struct.unpack("=I", data)[0] for level, key, data in control
                                 if (level, key) == (SOL_NETLINK, PKTINFO)]
                assert len(group_records) == 1, control
                group, = group_records
                assert sender == (0, 1 << (group - 1))
                if not args.linux_reference:
                    assert sequence == 0 and port == 0
                assert table == 254 and route_type == 1
                assert (group, kind, family, prefix, destination, struct.unpack("=I", attrs[4])[0],
                        attrs.get(5)) == wanted
                request = ROUTE.pack(family, 0, 0, 0, 0, 0, 0, 0, 0)
                present = any(dump_prefix == prefix and fields.get(1) == destination and
                              fields.get(4) == attrs[4] and fields.get(5) == attrs.get(5)
                              for _, dump_prefix, _, _, _, fields in dump(family, request, 100 + index))
                assert present == (kind == 24), wanted
                print(f"RDXNU_ROUTE_EVENT_{index}_PASS", flush=True)
                break

        for group in (IPV4_ROUTES, IPV6_ROUTES):
            endpoint.setsockopt(SOL_NETLINK, DROP_MEMBERSHIP, group)
        memberships = endpoint.getsockopt(SOL_NETLINK, LIST_MEMBERSHIPS, 64)
        assert not struct.unpack_from("=I", memberships)[0] & membership_mask
    print("RDXNU_ROUTE_EVENTS_PASS", flush=True)


if __name__ == "__main__":
    main()
