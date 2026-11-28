"""Verify the stock util-linux bind path and shared tmpfs behavior."""

import errno
import os
from pathlib import Path
import subprocess
import tempfile

from runtime_probe import syscall

def main():
    with tempfile.TemporaryDirectory(prefix="rdxnu-bind-") as directory:
        target = Path(directory)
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
                (alias / "nested").mkdir()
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
