"""Exercise native runtime mounts through the descriptor API used by libmount."""

import ctypes
import os
from pathlib import Path
import stat
import tempfile

LIBC = ctypes.CDLL(None, use_errno=True)
LIBC.syscall.restype = ctypes.c_long


def syscall(number, *args):
    result = LIBC.syscall(ctypes.c_long(number), *args)
    if result == -1:
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))
    return result


class MountAttr(ctypes.Structure):
    _fields_ = [(name, ctypes.c_uint64) for name in ("set", "clear", "propagation", "userns")]


def check_mount(parent, name, options, verify):
    target = parent / name
    target.mkdir()
    target_bytes = os.fsencode(target)
    source = name.encode()
    context = syscall(430, source, 1)
    try:
        assert syscall(431, context, 1, b"source", source, 0) == 0
        for key, value in options:
            assert syscall(431, context, 0 if value is None else 1, key, value, 0) == 0
        assert syscall(431, context, 6, None, None, 0) == 0
        tree = syscall(432, context, 1, 0)
        try:
            attrs = MountAttr(0xA, 0, 0, 0)
            assert syscall(442, tree, b"", 0x1000, ctypes.byref(attrs), ctypes.sizeof(attrs)) == 0
            assert syscall(429, tree, b"", -100, target_bytes, 4) == 0
        finally:
            os.close(tree)
    finally:
        os.close(context)

    try:
        flags = os.statvfs(target).f_flag
        assert flags & os.ST_NOSUID
        assert flags & os.ST_NOEXEC
        verify(target)
        print(f"RDXNU_MOUNTAPI_{name.upper()}_PASS", flush=True)
    finally:
        syscall(39, target_bytes, 0)
    target.rmdir()


def check_proc(target):
    assert "Name:" in (target / "self/status").read_text()


def check_sysfs(target):
    assert (target / "devices").is_dir()


def check_devices(target):
    assert stat.S_ISCHR((target / "null").stat().st_mode)
    assert stat.S_IMODE(target.stat().st_mode) == 0o750


def check_devpts(target):
    assert stat.S_ISCHR((target / "ptmx").stat().st_mode)
    assert stat.S_IMODE((target / "ptmx").stat().st_mode) == 0o666


if __name__ == "__main__":
    parent = Path(tempfile.mkdtemp(prefix="rdxnu-mountapi-"))
    check_mount(parent, "proc", (), check_proc)
    check_mount(parent, "sysfs", (), check_sysfs)
    check_mount(parent, "devtmpfs", ((b"mode", b"0750"),), check_devices)
    check_mount(parent, "devpts", ((b"newinstance", None), (b"gid", b"5"),
                                   (b"mode", b"0620"), (b"ptmxmode", b"0666")), check_devpts)
    parent.rmdir()
    print("RDXNU_RUNTIME_MOUNTAPI_PASS")
