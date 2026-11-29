"""Run inside an assigned Linux domain on a disposable Ethernet pair."""
import errno
import socket
import sys

SO_BINDTOIFINDEX = 62
IP_UNICAST_IF = 50
DESTINATION = ("198.51.100.9", 47043)
LEASE_ADDRESS = "192.0.2.66"


def loopback(family, address):
    with socket.socket(family, socket.SOCK_DGRAM) as receiver, \
            socket.socket(family, socket.SOCK_DGRAM) as sender:
        receiver.settimeout(2)
        receiver.bind((address, 0))
        sender.sendto(b"local datagram", receiver.getsockname())
        data, peer = receiver.recvfrom(64)
        assert data == b"local datagram"
        receiver.sendto(b"local reply", peer)
        sender.settimeout(2)
        assert sender.recv(64) == b"local reply"
    with socket.socket(family, socket.SOCK_STREAM) as listener, \
            socket.socket(family, socket.SOCK_STREAM) as client:
        listener.bind((address, 0))
        listener.listen()
        listener.settimeout(2)
        client.settimeout(2)
        client.connect(listener.getsockname())
        accepted, _ = listener.accept()
        with accepted:
            accepted.sendall(b"local stream")
            assert client.recv(64) == b"local stream"


def check_lease(interface):
    index = socket.if_nametoindex(interface)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        assert udp.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == 0
        assert udp.getsockopt(socket.IPPROTO_IP, IP_UNICAST_IF) == 0
        assert udp.sendto(b"unbound datagram", DESTINATION) == 16
        udp.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, index)
        assert udp.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == index
        udp.setsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX, 0)
        assert udp.getsockopt(socket.SOL_SOCKET, SO_BINDTOIFINDEX) == 0
        udp.connect(DESTINATION)
        assert udp.getsockname()[0] == LEASE_ADDRESS, udp.getsockname()
        assert udp.send(b"connected datagram") == 18
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as tcp:
        tcp.setblocking(False)
        result = tcp.connect_ex(DESTINATION)
        assert result in (0, errno.EINPROGRESS), result
        assert tcp.getsockname()[0] == LEASE_ADDRESS, tcp.getsockname()


def check_no_route():
    for kind in (socket.SOCK_DGRAM, socket.SOCK_STREAM):
        with socket.socket(socket.AF_INET, kind) as sock:
            sock.setblocking(False)
            error = sock.connect_ex(DESTINATION)
            assert error in (errno.ENETUNREACH, errno.EHOSTUNREACH), (kind, error)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        try:
            sock.sendto(b"no route", DESTINATION)
        except OSError as error:
            assert error.errno in (errno.ENETUNREACH, errno.EHOSTUNREACH), error
        else:
            raise AssertionError("sendto succeeded after the assigned route disappeared")


if __name__ == "__main__":
    loopback(socket.AF_INET, "127.0.0.1")
    loopback(socket.AF_INET6, "::1")
    if len(sys.argv) == 3 and sys.argv[2] == "no-route":
        check_no_route()
        print("RDXNU_DOMAIN_IPV4_NO_ROUTE_PASS", flush=True)
    else:
        check_lease(sys.argv[1])
        print("RDXNU_DOMAIN_IPV4_DEFAULT_ROUTE_PASS", flush=True)
