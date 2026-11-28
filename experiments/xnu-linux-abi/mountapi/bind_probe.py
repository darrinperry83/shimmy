"""Verify the stock util-linux bind path and shared tmpfs behavior."""

import errno
import os
from pathlib import Path
import stat
import subprocess
import tempfile

from runtime_probe import syscall

def check_permission_changes(source, alias):
    # The child warms its alias credentials before the source inode changes.
    ready_read, ready_write = os.pipe()
    retry_read, retry_write = os.pipe()
    child = os.fork()
    if child == 0:
        os.close(ready_read)
        os.close(retry_write)
        try:
            os.setgroups([])
            os.setgid(65534)
            os.setuid(65534)
            assert alias.read_text() == "shared inode"
            os.write(ready_write, b"1")
            assert os.read(retry_read, 1) == b"1"
            try:
                alias.read_text()
            except PermissionError:
                os._exit(0)
        except Exception:
            pass
        os._exit(1)

    os.close(ready_write)
    os.close(retry_read)
    try:
        assert os.read(ready_read, 1) == b"1"
        source.chmod(0o600)
        os.write(retry_write, b"1")
    finally:
        os.close(ready_read)
        os.close(retry_write)
        _, status = os.waitpid(child, 0)
    assert status == 0


def main():
    with tempfile.TemporaryDirectory(prefix="rdxnu-bind-") as directory:
        target = Path(directory)
        target.chmod(0o755)
        source = target / "source"
        alias = target / "alias"
        source.mkdir()
        alias.mkdir()
        subprocess.run(["mount", "-t", "tmpfs", "tmpfs", source], check=True)
        try:
            (source / "native").write_text("shared inode")
            subprocess.run(["mount", "--bind", "--make-private", source, alias], check=True)
            try:
                assert (alias / "native").read_text() == "shared inode"
                assert (source / "native").stat().st_ino == (alias / "native").stat().st_ino
                assert (source / "native").stat().st_dev == (alias / "native").stat().st_dev
                (alias / "native").chmod(0o644)
                assert stat.S_IMODE((source / "native").stat().st_mode) == 0o644
                check_permission_changes(source / "native", alias / "native")
                (alias / "nested").mkdir()
                os.chown(alias / "nested", 65534, 65534)
                backing = (source / "nested").stat()
                assert (backing.st_uid, backing.st_gid) == (65534, 65534)
                (alias / "nested" / "link").symlink_to("../native")
                assert os.readlink(source / "nested" / "link") == "../native"
                assert (alias / "nested" / "link").read_text() == "shared inode"
                os.chown(alias / "nested" / "link", 65534, 65534, follow_symlinks=False)
                assert (source / "nested" / "link").lstat().st_uid == 65534
                assert (source / "native").stat().st_uid == 0
                (alias / "nested" / "link").unlink()
                (alias / "nested" / "guest").write_text("created through alias")
                assert (source / "nested" / "guest").read_text() == "created through alias"
                (alias / "nested" / "guest").write_text("truncated")
                assert (source / "nested" / "guest").read_text() == "truncated"
                assert sorted(p.name for p in alias.iterdir()) == ["native", "nested"]
                for hold, mountpoint in ((source / "native", source), (alias / "native", alias)):
                    with hold.open():
                        try:
                            syscall(39, os.fsencode(mountpoint), 0)
                        except OSError as error:
                            assert error.errno == errno.EBUSY
                        else:
                            raise AssertionError("unmounted a busy attachment")
                mountinfo = Path("/proc/self/mountinfo").read_text()
                mounts = (line.split() for line in mountinfo.splitlines())
                entries = {entry[4]: entry for entry in mounts}
                assert entries[str(source)][0] != entries[str(alias)][0]
                assert entries[str(source)][2] == entries[str(alias)][2]
                assert entries[str(alias)][-3] == "tmpfs"
                (alias / "nested" / "guest").unlink()
                (alias / "nested").rmdir()
                assert not (source / "nested").exists()
            finally:
                syscall(39, os.fsencode(alias), 0)
            assert (source / "native").read_text() == "shared inode"
            assert not (alias / "native").exists()
        finally:
            syscall(39, os.fsencode(source), 0)
    print("RDXNU_TMPFS_BIND_PASS")


if __name__ == "__main__":
    main()
