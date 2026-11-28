"""Check native loopback traffic with the resolver's Linux socket ABI."""
import socket
import struct

IP_PKTINFO = 8
IP_RECVTTL = 12
SO_BINDTOIFINDEX = 62
LOOPBACK_INDEX = 1
LOOPBACK = "127.0.0.1"
STUB = "127.0.0.53"

with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as receiver:
    receiver.settimeout(5)
    receiver.setsockopt(socket.IPPROTO_IP, IP_PKTINFO, 1)
    receiver.setsockopt(socket.IPPROTO_IP, IP_RECVTTL, 1)
    receiver.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, LOOPBACK_INDEX)
    assert receiver.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == LOOPBACK_INDEX
    receiver.bind((STUB, 0))
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
        client.settimeout(5)
        client.setsockopt(socket.IPPROTO_IP, socket.IP_TTL, 33)
        client.bind((LOOPBACK, 0))
        assert client.sendto(b"dns query", receiver.getsockname()) == 9
        query, control, flags, sender = receiver.recvmsg(64, 128)
        assert query == b"dns query" and sender == client.getsockname()
        assert not flags & socket.MSG_CTRUNC
        entries = {(level, kind): payload for level, kind, payload in control}
        address = socket.inet_aton(STUB)
        assert struct.unpack("=i4s4s", entries[socket.IPPROTO_IP, IP_PKTINFO]) == (
            LOOPBACK_INDEX, address, address
        )
        assert struct.unpack("=i", entries[socket.IPPROTO_IP, socket.IP_TTL]) == (33,)
        reply_info = struct.pack("=i4s4s", LOOPBACK_INDEX, address, bytes(4))
        assert receiver.sendmsg([b"dns reply"], [(socket.IPPROTO_IP, IP_PKTINFO, reply_info)], 0, sender) == 9
        reply, source = client.recvfrom(64)
        assert reply == b"dns reply" and source == receiver.getsockname()

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as receiver:
    receiver.settimeout(5)
    receiver.setsockopt(socket.IPPROTO_IP, IP_PKTINFO, 1)
    receiver.setsockopt(socket.IPPROTO_IP, IP_RECVTTL, 1)
    receiver.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, LOOPBACK_INDEX)
    receiver.bind((STUB, 0))
    receiver.listen()
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as client:
        client.settimeout(5)
        client.connect(receiver.getsockname())
        connected, _ = receiver.accept()
        with connected:
            assert connected.getsockname()[0] == STUB
            assert connected.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == LOOPBACK_INDEX
            client.sendall(b"tcp")
            data = bytearray()
            while len(data) < 3:
                chunk = connected.recv(3 - len(data))
                assert chunk
                data.extend(chunk)
            assert data == b"tcp"

print("RDXNU_DNS_IPV4_LOOPBACK_PASS", flush=True)

with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as receiver:
    receiver.settimeout(5)
    receiver.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_RECVPKTINFO, 1)
    receiver.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_RECVHOPLIMIT, 1)
    receiver.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, LOOPBACK_INDEX)
    receiver.bind(("::1", 0))
    with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as client:
        client.settimeout(5)
        client.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_UNICAST_HOPS, 27)
        client.bind(("::1", 0))
        assert client.sendto(b"query6", receiver.getsockname()) == 6
        query, control, flags, sender = receiver.recvmsg(64, 128)
        assert query == b"query6" and sender == client.getsockname()
        assert not flags & socket.MSG_CTRUNC
        entries = {(level, kind): payload for level, kind, payload in control}
        addr = socket.inet_pton(socket.AF_INET6, "::1")
        assert struct.unpack("=16sI", entries[socket.IPPROTO_IPV6, socket.IPV6_PKTINFO]) == (
            addr, LOOPBACK_INDEX
        )
        assert struct.unpack("=i", entries[socket.IPPROTO_IPV6, socket.IPV6_HOPLIMIT]) == (27,)
        reply_info = struct.pack("=16sI", addr, LOOPBACK_INDEX)
        assert receiver.sendmsg([b"reply6"], [(socket.IPPROTO_IPV6, socket.IPV6_PKTINFO, reply_info)], 0, sender) == 6
        reply, source = client.recvfrom(64)
        assert reply == b"reply6" and source == receiver.getsockname()

print("RDXNU_DNS_LOOPBACK_PASS", flush=True)
