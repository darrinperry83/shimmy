#!/usr/bin/env python3
"""Build a separate Mac14,5/T6020 diagnostic kernel offline.

The source and previous physical build objects are copied to out/physical-handoff.
Only that copy is edited. This command never stages a boot volume or policy.
"""

import hashlib
import json
from pathlib import Path
import subprocess
import sys

import diagnostic_overlay

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent
OUT = PROJECT / 'out'
WORK = OUT / 'physical-handoff/console-root-diagnostic'
SOURCE = WORK / 'source'
TARGET_BASE = WORK / 'build'
TARGET = WORK / ('build-no-lto-no-bti-svc-probe-elf-arch-loader-linux-console-'
                 'terminal-memory-filemap-files-startup-kdk-bridge-paths-'
                 'process-interp-events-reactor-launch-subreaper-domain-pid-'
                 'mounts-physical-boot')
PHYSICAL = OUT / ('t6020/baseline-no-lto-no-bti-svc-probe-elf-arch-loader-'
                  'linux-console-terminal-memory-filemap-files-startup-'
                  'kdk-bridge-paths-process-interp-events-reactor-launch-'
                  'subreaper-domain-pid-mounts-physical-boot')


def digest(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def rebase_isolated_dependencies():
    """Make copied make dependencies point at the isolated source copy."""
    old = (str(OUT / 'xnu') + '/').encode()
    new = (str(SOURCE) + '/').encode()
    changed = 0
    for path in TARGET.rglob('*.d'):
        data = path.read_bytes()
        if old in data:
            path.write_bytes(data.replace(old, new))
            changed += 1
    return changed


def prepare():
    baseline = json.loads((PHYSICAL / 'build-result.json').read_text())
    kernel = Path(baseline['kernel'])
    if (baseline.get('state') != 'built' or baseline.get('returncode') != 0 or
            baseline.get('source_restored') is not True or
            baseline.get('physical_boot_experiment') is not True or
            baseline.get('machine') != 'T6020' or
            baseline.get('kernel_sha256') != digest(kernel)):
        raise ValueError('the pinned T6020 physical build no longer verifies')
    if SOURCE.exists() or TARGET.exists():
        if not (SOURCE.is_dir() and TARGET.is_dir() and
                digest(TARGET / 'obj/DEVELOPMENT_ARM64_T6020/kernel.development.t6020')
                == baseline['kernel_sha256']):
            raise ValueError('incomplete isolated source/build exists; inspect it before retrying')
        return baseline
    WORK.mkdir(parents=True, exist_ok=True)
    # Preserve timestamps so the copied object tree is an incremental control.
    subprocess.run(['rsync', '-a', '--exclude=BUILD/', str(OUT / 'xnu') + '/', str(SOURCE) + '/'],
                   check=True)
    subprocess.run(['cp', '-cRp', str(PHYSICAL), str(TARGET)], check=True)
    rebase_isolated_dependencies()
    source_commit = subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD'],
                                            text=True).strip()
    if source_commit != 'ac9718fb1af618d5ce8678d0dc6e8a58f252216f':
        raise ValueError('isolated XNU copy is not the pinned revision')
    return baseline


def main():
    baseline = prepare()
    sys.path.insert(0, str(PROJECT))
    import build_vm_baseline
    build_vm_baseline.XNU = SOURCE
    build_vm_baseline.KERNEL_BUILD_LOCK = WORK / 'kernel-build.lock'
    build_vm_baseline.target_paths = lambda machine: (
        TARGET_BASE, OUT / 'kernel-build-result.json') if machine == 'T6020' else (
        None, None)
    original_edits = build_vm_baseline.personality_edits
    marker_receipt = {}

    def with_markers(root, args):
        edits = diagnostic_overlay.overlay(root, original_edits(root, args))
        marker_receipt.update(diagnostic_overlay.receipt(root, edits))
        return edits

    build_vm_baseline.personality_edits = with_markers
    sys.argv = [str(PROJECT / 'build_vm_baseline.py'), '--machine', 'T6020',
                '--no-lto', '--no-bti', '--with-linux-mounts', '--with-physical-boot']
    build_vm_baseline.main()
    result = json.loads((TARGET / 'build-result.json').read_text())
    kernel = Path(result['kernel'])
    data = kernel.read_bytes()
    markers = (diagnostic_overlay.CONSOLE_MARKER,
               diagnostic_overlay.PRE_ROOT_MARKER,
               diagnostic_overlay.POST_ROOT_MARKER)
    if (result.get('state') != 'built' or result.get('source_restored') is not True or
            any(data.count(marker.encode()) != 1 for marker in markers)):
        raise ValueError('isolated build did not retain all unique diagnostic markers')
    report = {'schema': 1, 'state': 'compiled-offline', 'machine': 'T6020',
              'model': 'Mac14,5', 'board': 'j414cap', 'build': '25F80',
              'source_commit': 'ac9718fb1af618d5ce8678d0dc6e8a58f252216f',
              'base_physical_kernel_sha256': baseline['kernel_sha256'],
              'kernel': str(kernel), 'kernel_sha256': digest(kernel),
              'uuid_output': result['uuid_output'], 'build_report': str(TARGET / 'build-result.json'),
              'diagnostic_overlay': marker_receipt,
              'linked_collection_proof': False, 'physical_boot_observed': False,
              'installed': False}
    (WORK / 'diagnostic-kernel.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
