"""Exercise Pacman's path-beneath policy and the lifetime of its restrictions."""

import ctypes
import errno
import os
from pathlib import Path
import struct
import tempfile

LIBC = ctypes.CDLL(None, use_errno=True)
LIBC.syscall.restype = ctypes.c_long
EXECUTE = 1
WRITE_FILE = 1 << 1
READ_FILE = 1 << 2
READ_DIR = 1 << 3
REMOVE_FILE = 1 << 5
MAKE_REG = 1 << 8


def syscall(number, *args):
    result = LIBC.syscall(ctypes.c_long(number), *args)
    if result == -1:
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))
    return result


def add_rule(ruleset, directory, rights):
    fd = os.open(directory, os.O_PATH | os.O_DIRECTORY | os.O_CLOEXEC)
    try:
        data = ctypes.create_string_buffer(struct.pack("=Qi", rights, fd))
        syscall(445, ruleset, 1, data, 0)
    finally:
        os.close(fd)


def denied(error, operation, *args):
    try:
        operation(*args)
    except OSError as failure:
        assert failure.errno == error, failure
    else:
        raise AssertionError("operation unexpectedly succeeded")


def check(cache, outside):
    version = syscall(444, 0, 0, 1)
    assert version >= 1
    assert LIBC.prctl(38, 1, 0, 0, 0) == 0
    read = READ_FILE | READ_DIR
    write = WRITE_FILE | REMOVE_FILE | MAKE_REG
    attr = ctypes.c_uint64(EXECUTE | read | write)
    ruleset = syscall(444, ctypes.byref(attr), ctypes.sizeof(attr), 0)
    add_rule(ruleset, "/", read)
    add_rule(ruleset, cache, read | write)
    alias = os.dup(ruleset)
    os.close(ruleset)
    syscall(446, alias, 0)
    add_rule(alias, outside, read | write)
    os.close(alias)

    part = cache / "package.part"
    package = cache / "package"
    part.write_bytes(b"payload")
    part.rename(package)
    assert package.read_bytes() == b"payload"
    assert (outside / "original").read_bytes() == b"original"
    denied(errno.EACCES, (outside / "blocked").write_bytes, b"forbidden")
    denied(errno.EACCES, (outside / "hardlink").write_bytes, b"forbidden")
    denied(errno.EACCES, package.rename, outside / "moved-package")
    denied(errno.EXDEV, package.rename, cache / "other" / "moved-package")
    denied(errno.EACCES, os.execve, "/usr/bin/true", ("true",), {})
    package.unlink()
    child = os.fork()
    if child == 0:
        try:
            denied(errno.EACCES, (outside / "child").write_bytes, b"forbidden")
        except BaseException:
            os._exit(1)
        os._exit(0)
    assert os.waitstatus_to_exitcode(os.waitpid(child, 0)[1]) == 0


def check_after_exec(cache, outside):
    assert LIBC.prctl(38, 1, 0, 0, 0) == 0
    attr = ctypes.c_uint64(EXECUTE | WRITE_FILE | MAKE_REG)
    ruleset = syscall(444, ctypes.byref(attr), ctypes.sizeof(attr), 0)
    add_rule(ruleset, "/", EXECUTE)
    add_rule(ruleset, cache, WRITE_FILE | MAKE_REG)
    syscall(446, ruleset, 0)
    os.close(ruleset)
    script = 'printf allowed > "$1" || exit 1; if printf denied > "$2"; then exit 2; fi'
    os.execve("/usr/bin/bash", ("bash", "-c", script, "probe",
                              str(cache / "after-exec"), str(outside / "after-exec")), {})


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as root:
        cache, outside = (Path(root) / name for name in ("cache", "outside"))
        cache.mkdir()
        outside.mkdir()
        (cache / "other").mkdir()
        (outside / "original").write_bytes(b"original")
        (cache / "alias").write_bytes(b"file with two names")
        os.link(cache / "alias", outside / "hardlink")
        child = os.fork()
        if child == 0:
            try:
                check(cache, outside)
            except BaseException:
                import traceback

                traceback.print_exc()
                os._exit(1)
            os._exit(0)
        assert os.waitstatus_to_exitcode(os.waitpid(child, 0)[1]) == 0
        child = os.fork()
        if child == 0:
            try:
                check_after_exec(cache, outside)
            except BaseException:
                import traceback

                traceback.print_exc()
                os._exit(1)
        assert os.waitstatus_to_exitcode(os.waitpid(child, 0)[1]) == 0
        assert (cache / "after-exec").read_bytes() == b"allowed"
        assert not (outside / "after-exec").exists()
    print("RDXNU_LANDLOCK_POLICY_PASS")
