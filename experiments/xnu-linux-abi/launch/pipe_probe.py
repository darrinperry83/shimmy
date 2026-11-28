"""Exercise native pipe2 flags and publication in a multithreaded guest."""

import ctypes
import errno
import fcntl
import os
import threading


def check_pipe():
    reader, writer = os.pipe2(os.O_CLOEXEC | os.O_NONBLOCK)
    try:
        for fd in (reader, writer):
            assert fcntl.fcntl(fd, fcntl.F_GETFD) & fcntl.FD_CLOEXEC
            assert fcntl.fcntl(fd, fcntl.F_GETFL) & os.O_NONBLOCK
        try:
            os.read(reader, 1)
        except BlockingIOError as error:
            assert error.errno == errno.EAGAIN
        else:
            raise AssertionError("empty nonblocking pipe did not report EAGAIN")
        assert os.write(writer, b"x") == 1
        assert os.read(reader, 1) == b"x"
    finally:
        os.close(reader)
        os.close(writer)

    before = set(os.listdir("/proc/self/fd"))
    libc = ctypes.CDLL(None, use_errno=True)
    libc.syscall.restype = ctypes.c_long
    assert libc.syscall(59, ctypes.c_void_p(), os.O_CLOEXEC) == -1
    assert ctypes.get_errno() == errno.EFAULT
    assert set(os.listdir("/proc/self/fd")) == before


if __name__ == "__main__":
    errors = []

    def worker():
        try:
            check_pipe()
        except BaseException as error:
            errors.append(error)

    thread = threading.Thread(target=worker)
    thread.start()
    thread.join()
    if errors:
        raise errors[0]
    print("RDXNU_THREADED_PIPE2_PASS")
