"""Check userspace udev multicast delivery, credentials, and group isolation."""

import argparse
import errno
import os
import socket
import struct


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xnu", action="store_true")
    args = parser.parse_args()

    protocol = 15  # NETLINK_KOBJECT_UEVENT
    with (socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, protocol) as send,
          socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, protocol) as receive,
          socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, protocol) as kernel_group):
        send.bind((0, 0))
        receive.bind((0, 2))
        kernel_group.bind((0, 1))
        receive.setsockopt(socket.SOL_SOCKET, socket.SO_PASSCRED, 1)
        receive.settimeout(4)
        kernel_group.setblocking(False)
        payload = b"RDXNU multicast from the udev group"
        assert send.sendmsg([payload[:10], payload[10:]], [], 0, (0, 2)) == len(payload)
        message, control, flags, source = receive.recvmsg(4096, 128)
        assert message == payload and not flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)
        assert source == (send.getsockname()[0], 2)
        credentials, = (struct.unpack("=iII", data) for level, kind, data in control
                        if (level, kind) == (socket.SOL_SOCKET, socket.SCM_CREDENTIALS))
        assert credentials == (os.getpid(), os.getuid(), os.getgid())
        try:
            kernel_group.recv(4096)
        except BlockingIOError:
            pass
        else:
            raise AssertionError("userspace payload reached the kernel multicast group")

        if args.xnu:
            try:
                send.sendto(payload, (0, 1))
            except OSError as error:
                assert error.errno == errno.EOPNOTSUPP
            else:
                raise AssertionError("userspace injection into the kernel group succeeded")

            child = os.fork()
            if child == 0:
                os.setgroups([])
                os.setgid(65534)
                os.setuid(65534)
                try:
                    send.sendto(payload, (0, 2))
                except OSError as error:
                    os._exit(0 if error.errno == errno.EPERM else 1)
                os._exit(2)
            _, status = os.waitpid(child, 0)
            assert status == 0, status

    print("RDXNU_UDEV_MULTICAST_PASS", flush=True)


if __name__ == "__main__":
    main()
