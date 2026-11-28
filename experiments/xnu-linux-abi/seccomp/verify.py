#!/usr/bin/env python3
"""Verify Linux syscall filters on AArch64 Linux and VMAPPLE."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

ABI = Path(__file__).resolve().parent.parent
OUT = ABI / "out/seccomp-reference"
IMAGE = "sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443"
MARKER = "LINUX_SECCOMP_FILTER_FORK_EXEC_PASS"
PROGRAM = "/usr/bin/rdxnu-seccomp-probe"
PROBE = OUT / "probe"
RUNNER = OUT / "native-run"
RECEIPT = OUT / "verification.json"
SOURCES = (ABI / "seccomp/probe.c", ABI / "vfork/run.c")


def fixture():
    return {str(p.relative_to(ABI)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in (*SOURCES, PROBE, RUNNER)}


def linux():
    OUT.mkdir(parents=True, exist_ok=True)
    container = ["docker", "run", "--rm", "--network", "none"]
    cmd = ("cc -O2 -pthread -Wall -Wextra -Werror /work/seccomp/probe.c "
           "-o /work/out/seccomp-reference/probe && chmod 755 /work/out/seccomp-reference/probe")
    subprocess.run([*container, "-v", f"{ABI}:/work", IMAGE, "sh", "-c", cmd],
                   check=True, timeout=40)
    logs = []
    for user in ([], ["--user", "65534:65534"]):
        log = subprocess.check_output(
            [*container, *user, "-v", f"{ABI}:/work:ro", IMAGE, "sh", "-c",
             "ulimit -c 0; exec /work/out/seccomp-reference/probe"], text=True, timeout=40)
        if MARKER not in log:
            raise RuntimeError(log)
        logs.append(log)
    (OUT / "linux-reference.log").write_text("".join(logs))
    subprocess.run(
        ["xcrun", "clang", "-O2", "-Wall", "-Wextra", "-Werror",
         f'-DRD_GUEST_PROBE="{PROGRAM}"', str(SOURCES[1]), "-o", str(RUNNER)],
        check=True, timeout=40)
    result = {"image": IMAGE, "linux_reference_pass": True, "fixture": fixture()}
    RECEIPT.write_text(json.dumps(result, indent=2) + "\n")
    return result


def vm():
    sys.path[:0] = [str(ABI), str(ABI / "installer")]
    from audit_personality import audit
    from start_vm_tty import deploy
    from vm_volume import MANIFEST, TARGET, container, ensure_root_idle, rpc, verify, volume_lock

    reference = json.loads(RECEIPT.read_text())
    if not reference["linux_reference_pass"] or reference["fixture"] != fixture():
        raise ValueError("Seccomp fixture differs from its Linux reference")
    runner = "/Library/RDXNU-P0/seccomp-native-run"
    guest = TARGET + PROGRAM
    with volume_lock():
        ensure_root_idle()
        verify(json.loads(MANIFEST.read_text()), container())
        uuid = rpc("/usr/sbin/sysctl", "-n", "kern.uuid").decode().strip()
        candidates = [p.parent for p in (ABI / "out/vmapple").glob("*mounts/collection-result.json")
                      if json.loads(p.read_text())["kernel_uuid"] == uuid]
        if len(candidates) != 1:
            raise ValueError("Expected exactly one matching VMAPPLE candidate")
        source = audit(candidates[0])
        try:
            for file, dest in ((PROBE, guest), (RUNNER, runner)):
                deploy(file, dest)
                rpc("/bin/chmod", "755", dest)
            env = dict(os.environ, TART_HOME=str(ABI / "out/vm"))
            tart = str(ABI / "out/vm-tools/tart.app/Contents/MacOS/tart")
            cases = {}
            for key, args in (("root", []), ("nonroot", ["nonroot"])):
                result = subprocess.run([tart, "exec", "rdxnu-25f80", runner, TARGET, *args],
                                        env=env, capture_output=True, text=True, timeout=35)
                log = result.stdout + result.stderr
                (OUT / f"vm-{key}.log").write_text(log)
                cases[key] = {"status": result.returncode,
                              "pass": result.returncode == 0 and MARKER in log}
        finally:
            rpc("/bin/rm", "-f", guest, runner)
        deadline = time.monotonic() + 5
        while True:
            live = int(rpc("/usr/sbin/sysctl", "-n", "kern.rdxnu_seccomp_live"))
            if not live or time.monotonic() >= deadline:
                break
            time.sleep(0.1)
    report = {"kernel_uuid": uuid, "reference": reference, "source_audit": source,
              "cases": cases, "live_filters": live,
              "vm_pass": not live and all(item["pass"] for item in cases.values())}
    (OUT / "vm-verification.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vm", action="store_true", help="Run the verified ELF in the test VM")
    args = parser.parse_args()
    report = vm() if args.vm else linux()
    print(json.dumps(report, indent=2))
    if args.vm and not report["vm_pass"]:
        for path in OUT.glob("vm-*.log"):
            print(path.read_text(), file=sys.stderr)
        raise SystemExit(1)
