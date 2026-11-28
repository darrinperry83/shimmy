#!/usr/bin/env python3
"""Freeze Linux contracts and, optionally, their current native baseline.

A failed native contract is retained as evidence, never converted to a pass.
Infrastructure failures abort preparation instead of becoming expected failures.
"""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

ABI = Path(__file__).resolve().parent.parent
VARIANTS = [
    ("legacy-visibility", ["--visibility-only"], "mountnotify-visibility"),
    ("legacy-ppoll", [], "mountnotify"),
    ("legacy-epoll", ["--epoll"], "mountnotify-epoll"),
    ("newapi-visibility", ["--visibility-only", "--new-api"], "mountnotify-visibility-newapi"),
    ("newapi-ppoll", ["--new-api"], "mountnotify-newapi"),
    ("newapi-epoll", ["--epoll", "--new-api"], "mountnotify-epoll-newapi"),
]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def execute(script, flags, log):
    with log.open("wb") as output:
        result = subprocess.run(
            [sys.executable, str(ABI / "mountnotify" / script), *flags],
            stdout=output, stderr=subprocess.STDOUT, timeout=180,
        )
    return result.returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native-baseline", action="store_true",
                        help="requires the VM root idle and frontend stopped")
    args = parser.parse_args()
    archive = ABI / "out/mountnotify-preparation" / str(time.time_ns())
    archive.mkdir(parents=True)
    report = dict(artifacts=str(archive.relative_to(ABI)), variants={},
                  preparation_complete=False, full_init_boot_pass=False)
    kernels = set()
    for name, flags, directory in VARIANTS:
        print("Preparing " + name, flush=True)
        target = archive / name
        target.mkdir()
        reference_log = target / "reference-run.log"
        if execute("verify.py", flags, reference_log):
            raise RuntimeError("Linux reference failed: " + str(reference_log))
        fixture_dir = ABI / "out" / directory
        fixture = json.loads((fixture_dir / "verification.json").read_text())
        if not fixture["linux_reference_pass"]:
            raise ValueError("Linux reference did not qualify")
        item = dict(linux_reference=fixture)
        files = ["probe", "run", "linux-reference.log", "verification.json"]
        if args.native_baseline:
            # Diagnose writes a structured result for genuine runtime failures.
            # A crash, missing report, stale source or wrong artifacts must abort.
            native_log = target / "native-run.log"
            (fixture_dir / "runtime-verification.json").unlink(missing_ok=True)
            code = execute("diagnose_vm.py", flags, native_log)
            native = json.loads((fixture_dir / "runtime-verification.json").read_text())
            if code not in (0, 1) or not native.get("statuses"):
                raise RuntimeError("Native baseline incomplete: " + str(native_log))
            if native["fixture"] != fixture:
                raise ValueError("Native baseline used different artifacts")
            source = native["source_audit"]
            if not source["all_compiled_overlays_match"] or not source["source_restored"]:
                raise ValueError("Native source audit failed")
            if any(native["cleanup_samples"][-1]["counts"].values()):
                raise ValueError("Native baseline leaked resources")
            if any(status not in (0, 1) for status in native["statuses"]):
                raise ValueError("Native supervisor failed or timed out")
            passed = native["native_mount_visibility_pass"]
            if (code == 0) != passed:
                raise ValueError("Native result and exit status disagree")
            if not passed:
                failure = "".join(p.read_text() for p in fixture_dir.glob("vm-*-stderr.log"))
                if "MOUNT_NOTIFY_CHECK " not in failure:
                    raise ValueError("Native failure was not a fixture assertion")
            kernels.add(native["kernel_uuid"])
            item["native_baseline"] = native
            files += ["runtime-verification.json"]
            files += sorted(p.name for p in fixture_dir.glob("vm-*-*.log"))
        for filename in files:
            shutil.copy2(fixture_dir / filename, target / filename)
        item["archive_sha256"] = {
            p.name: digest(p) for p in sorted(target.iterdir()) if p.is_file()
        }
        report["variants"][name] = item
        (archive / "preparation.json").write_text(json.dumps(report, indent=2) + "\n")
    if len(kernels) > 1:
        raise ValueError("Kernel changed while collecting baseline")
    report["preparation_complete"] = True
    report["linux_reference_pass"] = True
    report["native_baseline_kernel_uuid"] = next(iter(kernels), None)
    (archive / "preparation.json").write_text(json.dumps(report, indent=2) + "\n")
    # Deliberately do not replace checked-in historical preparation evidence.
    print(str(archive / "preparation.json"))


if __name__ == "__main__":
    main()
