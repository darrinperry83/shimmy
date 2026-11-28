#!/usr/bin/env python3
"""Verify glibc threads with the same ELF on AArch64 Linux and VMAPPLE."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ABI = Path(__file__).resolve().parent.parent
OUT = ABI / "out/threads"
IMAGE = "sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443"
MARKER = "LINUX_PTHREAD_TLS_JOIN_AND_EXIT_PASS"
PROGRAM = "/usr/bin/rdxnu-pthread-probe"
PROBE = OUT / "pthread-probe"
RUNNER = OUT / "native-run"
RECEIPT = OUT / "verification.json"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(command, timeout=40, env=None):
    result = subprocess.run(command, capture_output=True, text=True, timeout=timeout, env=env)
    return result.returncode, result.stdout + result.stderr


def linux():
    OUT.mkdir(parents=True, exist_ok=True)
    command = ["docker", "run", "--rm", "--network", "none"]
    bind = ["-v", f"{ABI}:/work"]
    build = "cc -O2 -pthread -Wall -Wextra -Werror /work/threads/probe.c -o /work/out/threads/pthread-probe"
    rc, text = run([*command, *bind, IMAGE, "sh", "-c", build])
    if rc:
        raise RuntimeError(text)
    rc, text = run(["xcrun", "clang", "-O2", "-Wall", "-Wextra", "-Werror",
                    f'-DRD_GUEST_PROBE="{PROGRAM}"', str(ABI / "vfork/run.c"), "-o", str(RUNNER)])
    if rc:
        raise RuntimeError(text)
    logs = []
    for user in ([], ["--user", "65534:65534"]):
        rc, text = run([*command, *user, "-v", f"{ABI}:/work:ro", IMAGE,
                        "/work/out/threads/pthread-probe"])
        if rc or MARKER not in text:
            raise RuntimeError(text)
        logs.append(text)
    (OUT / "linux-reference.log").write_text("".join(logs))
    report = {"image": IMAGE, "linux_reference_pass": True, "probe_sha256": digest(PROBE),
              "native_runner_sha256": digest(RUNNER), "probe_source_sha256": digest(ABI / "threads/probe.c"),
              "native_runner_source_sha256": digest(ABI / "vfork/run.c")}
    RECEIPT.write_text(json.dumps(report, indent=2) + "\n")
    return report


def vm():
    sys.path[:0] = [str(ABI), str(ABI / "installer")]
    from audit_personality import audit
    from start_vm_tty import deploy
    from vm_volume import MANIFEST, TARGET, container, ensure_root_idle, rpc, verify, volume_lock

    reference = json.loads(RECEIPT.read_text())
    files = {"probe": PROBE, "native_runner": RUNNER,
             "probe_source": ABI / "threads/probe.c", "native_runner_source": ABI / "vfork/run.c"}
    if not reference["linux_reference_pass"] or any(
        digest(path) != reference[name + "_sha256"] for name, path in files.items()
    ):
        raise ValueError("Thread fixture must match its AArch64 Linux reference")
    with volume_lock():
        ensure_root_idle()
        verify(json.loads(MANIFEST.read_text()), container())
        uuid = rpc("/usr/sbin/sysctl", "-n", "kern.uuid").decode().strip()
        candidates = [p.parent for p in (ABI / "out/vmapple").glob("*mounts/collection-result.json")
                      if json.loads(p.read_text())["kernel_uuid"] == uuid]
        if len(candidates) != 1:
            raise ValueError("Expected exactly one matching VMAPPLE candidate")
        source = audit(candidates[0])
        runner = "/Library/RDXNU-P0/pthread-native-run"
        guest = TARGET + PROGRAM
        env = dict(os.environ, TART_HOME=str(ABI / "out/vm"))
        tart = str(ABI / "out/vm-tools/tart.app/Contents/MacOS/tart")
        results = {}
        try:
            for file, dest in ((PROBE, guest), (RUNNER, runner)):
                deploy(file, dest)
                rpc("/bin/chmod", "755", dest)
            for user, flags in (("root", []), ("nonroot", ["nonroot"])):
                status, log = run([tart, "exec", "rdxnu-25f80", runner, TARGET, *flags], env=env)
                (OUT / f"vm-{user}.log").write_text(log)
                results[user] = {"status": status, "pass": status == 0 and MARKER in log}
        finally:
            rpc("/bin/rm", "-f", guest, runner)
    report = {"kernel_uuid": uuid, "fixture": reference, "source_audit": source,
              "cases": results, "vm_pass": all(case["pass"] for case in results.values())}
    (OUT / "vm-verification.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vm", action="store_true", help="Run the verified ELF in the test VM")
    args = parser.parse_args()
    report = vm() if args.vm else linux()
    print(json.dumps(report, indent=2))
    if args.vm and not report["vm_pass"]:
        raise SystemExit(1)
