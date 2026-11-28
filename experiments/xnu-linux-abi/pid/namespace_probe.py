"""Exercise the PID namespace used by the stock Arch util-linux command."""

import ctypes
import errno
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


LIBC = ctypes.CDLL(None, use_errno=True)
LIBC.syscall.restype = ctypes.c_long
NEWPID = 0x20000000


def syscall(number, *args):
    result = LIBC.syscall(number, *args)
    if result == -1:
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))
    return result


def inner(outer_pid):
    assert os.getpid() == 1
    assert os.getppid() == 0
    assert int(os.readlink("/proc/self")) != 1
    try:
        os.kill(outer_pid, 0)
    except ProcessLookupError:
        pass
    else:
        raise AssertionError("a child namespace addressed a process in its parent namespace")

    with tempfile.TemporaryDirectory(prefix="rdxnu-pidns-") as directory:
        proc = Path(directory)
        syscall(40, b"proc", os.fsencode(proc), b"proc", 0, None)
        try:
            assert os.readlink(proc / "self") == "1"
            status = dict(line.split(":", 1) for line in (proc / "1/status").read_text().splitlines())
            assert int(status["Pid"]) == 1 and int(status["PPid"]) == 0
            assert not (proc / str(outer_pid)).exists()
            assert sorted(entry.name for entry in proc.iterdir() if entry.name.isdigit()) == ["1"]

            reader, writer = os.pipe()
            parent = os.fork()
            if parent == 0:
                os.close(reader)
                orphan = os.fork()
                if orphan == 0:
                    # The parent reports the orphan PID before exit; the initial
                    # namespace's init must not become the orphan's parent.
                    for _ in range(1000):
                        if os.getppid() == 1:
                            break
                        time.sleep(0.001)
                    os._exit(43 if os.getppid() == 1 else 44)
                os.write(writer, f"{orphan}\n".encode())
                os._exit(42)
            os.close(writer)
            orphan = int(os.read(reader, 32))
            os.close(reader)
            assert os.waitpid(parent, 0) == (parent, 42 << 8)
            event = os.waitid(os.P_PID, orphan, os.WEXITED | os.WNOWAIT)
            assert event.si_pid == orphan and event.si_status == 43
            assert os.waitpid(orphan, 0) == (orphan, 43 << 8)
        finally:
            syscall(39, os.fsencode(proc), 0)


def closed_namespace():
    controller = os.fork()
    if controller == 0:
        try:
            before = os.getpid()
            assert syscall(97, NEWPID) == 0
            assert os.getpid() == before
            init = os.fork()
            if init == 0:
                os._exit(0 if os.getpid() == 1 else 1)
            assert os.waitpid(init, 0) == (init, 0)
            try:
                extra = os.fork()
            except OSError as error:
                assert error.errno == errno.ENOMEM
            else:
                if extra == 0:
                    os._exit(1)
                os.waitpid(extra, 0)
                raise AssertionError("fork succeeded after namespace init exited")
        except BaseException:
            import traceback
            traceback.print_exc()
            os._exit(1)
        os._exit(0)
    assert os.waitpid(controller, 0) == (controller, 0)


if __name__ == "__main__":
    if len(sys.argv) != 1:
        inner(int(sys.argv[1]))
    else:
        subprocess.run(["unshare", "--fork", "--pid", sys.executable, __file__, str(os.getpid())],
                       check=True, timeout=20)
        closed_namespace()
        print("RDXNU_PID_NAMESPACE_PASS")
