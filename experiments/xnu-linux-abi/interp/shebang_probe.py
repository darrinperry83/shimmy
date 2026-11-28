"""Exercise direct exec of a Linux interpreter script inside an owned domain."""
import errno
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

with TemporaryDirectory() as directory:
    script = Path(directory) / "argument-check"
    script.write_text(
        '#!/usr/bin/bash -e\n'
        '[[ "$0" == "$2" && "$1" == "argument with spaces" && $- == *e* ]]\n'
        'printf "RDXNU_SHEBANG_EXEC_PASS\\n"\n'
    )
    script.chmod(0o700)
    result = subprocess.run(
        [str(script), "argument with spaces", str(script)],
        check=True, capture_output=True, text=True, timeout=5,
    )
    assert result.stdout == "RDXNU_SHEBANG_EXEC_PASS\n"
    print(result.stdout, end="")
    if len(sys.argv) == 2:
        script.write_text(f"#!{sys.argv[1]}\n")
        try:
            subprocess.run([str(script)], check=True, timeout=5)
        except OSError as error:
            assert error.errno == errno.ENOEXEC, error
            print("RDXNU_SHEBANG_MACHO_REFUSED")
        else:
            raise AssertionError("Mach-O interpreter was accepted inside the Linux domain")
