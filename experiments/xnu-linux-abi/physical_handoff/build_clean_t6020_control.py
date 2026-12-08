#!/usr/bin/env python3
"""Build an isolated, source-built T6020 XNU control without personality overlays.

This creates only local files under out/physical-handoff/clean-t6020-control.
It does not install, bless, select, or boot anything.
"""

import argparse
import fcntl
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent
OUT = PROJECT / 'out'
WORK = OUT / 'physical-handoff/clean-t6020-control'
SOURCE = WORK / 'source'
TARGET_BASE = WORK / 'build'
TARGET = WORK / 'build-no-lto-no-bti'
RECEIPT = WORK / 'clean-kernel.json'
PINNED_SOURCE_COMMIT = 'ac9718fb1af618d5ce8678d0dc6e8a58f252216f'
PINNED_TRACKED_SUPPORT = {
    'config/IOKit.arm64.MacOSX.exports': '74f480b7d502ef372fd453c27242ff842af7e47c7178f4186229f62ced65828b',
    'iokit/conf/files': '04096e3bef783396d760a3a83f4a1389b0b3bba7337d8110068450978052947d',
    # build_vm_baseline temporarily uses the clean committed version, then restores this prepared source.
    'osfmk/arm64/sleh.c': 'fe78aa1c1ac80f9b2d1457bd6269ae76e0242fb924933c5b908275a33864bdbb',
}
PINNED_ADDED_SUPPORT = {
    '.rdxnu-sep-source.json': '93235c76c41e910a3a7fb8365ca0ddf9356f5ed3be1b7b93942456426e24376d',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/API.h': '59944799a945890bb2da3cc8aaf22357e14de3ea86e4d1ec48f96a7e8a5e94bb',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/Acceleration.h': 'd131e3436e984c7e59e6684222f405f6f54f936c69151d27dd45748b394c4e5e',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/Closure.h': '50edac7229381d0a4a19f9af7b73b55d0d405a63d78c293abc70bc48d7718087',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/Context.h': 'acaf2f0e4eb9971db9a2ea025dad4be087dbd5cf6c714e40c720b05b5449f722',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/Kernel.h': 'e786a99b0221e67e501ad0229596b80ff6bb6fc95a7c9c23f092750bbcd28658',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/Return.h': '1d4bb64a6b43a3b32d5245a46be972c24958be309f4a145d07df1f7816604d2d',
    'EXTERNAL_HEADERS/CoreEntitlements/V2/StackProtector.h': '59c8c412b4e5f8095face48c44e5942f3446c6bd3277473eecc069b09e9b6f91',
    'iokit/IOKit/SEPHibernator.h': '98070202f3d5c674fe5e16d737cb9e9dd8dd868e850b3b7a846b79e846ff4728',
    'iokit/Kernel/SEPHibernator.cpp': '8a22d12b272e80f0e40124d398236feb986b99ac3c33cbe85209ac4894cd51c6',
    # Present in the prepared source, but never referenced by this build's committed sleh.c.
    'osfmk/arm64/rdxnu_linux_probe.h': 'd1893e0c9026d8c7214ffc0be4fb79d053c1a39a18a70ece9b494375f2494f00',
}


def digest(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def source_revision():
    return subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD'],
                                   text=True).strip()


def source_snapshot():
    """Pin all changes from the source commit, including build support files."""
    if source_revision() != PINNED_SOURCE_COMMIT:
        raise ValueError('isolated XNU source revision changed')
    def listed(*args):
        return subprocess.check_output(['git', '-C', str(SOURCE), *args],
                                       text=True).splitlines()
    tracked = listed('diff', '--name-only')
    added = listed('ls-files', '--others', '--exclude-standard')
    staged = listed('diff', '--cached', '--name-only')
    if (set(tracked) != set(PINNED_TRACKED_SUPPORT)
            or set(added) != set(PINNED_ADDED_SUPPORT) or staged):
        raise ValueError('isolated source has unpinned tracked or added files')
    observed = {relative: digest(SOURCE / relative) for relative in tracked + added}
    if observed != PINNED_TRACKED_SUPPORT | PINNED_ADDED_SUPPORT:
        raise ValueError('isolated source build-support bytes changed')
    return observed


def prepare_source():
    if SOURCE.exists():
        if not SOURCE.is_dir():
            raise ValueError('existing isolated source is not a directory')
        return source_snapshot()
    WORK.mkdir(parents=True, exist_ok=True)
    # A concurrent build temporarily replaces sleh.c and the BTI header. Hold
    # its shared lock while making the source snapshot.
    with (OUT / 'kernel-build.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        subprocess.run(['rsync', '-a', '--exclude=BUILD/', str(OUT / 'xnu') + '/',
                        str(SOURCE) + '/'], check=True)
    return source_snapshot()


def check_build(result):
    kernel = Path(result['kernel']).resolve()
    flags = ('elf_experiment', 'arch_loader_experiment', 'linux_console_experiment',
             'linux_terminal_experiment', 'linux_core_experiment',
             'linux_memory_experiment', 'linux_filemap_experiment',
             'linux_files_experiment', 'linux_startup_experiment',
             'linux_paths_experiment', 'linux_launch_experiment',
             'linux_subreaper_experiment', 'linux_domain_experiment',
             'linux_pid_experiment', 'linux_mounts_experiment',
             'linux_reactor_experiment', 'linux_events_experiment',
             'linux_interp_experiment', 'linux_process_experiment',
             'physical_boot_experiment')
    if (kernel != (TARGET / 'obj/DEVELOPMENT_ARM64_T6020/kernel.development.t6020').resolve()
            or result.get('state') != 'built' or result.get('returncode') != 0
            or result.get('machine') != 'T6020'
            or result.get('configuration') != 'DEVELOPMENT'
            or result.get('source_restored') is not True
            or result.get('svc_probe_present') is not False
            or result.get('lto_disabled') is not True
            or result.get('bti_disabled') is not True
            or result.get('bti_enforcement_disabled') is not True
            or result.get('startup_entry_mode') is not None
            or result.get('elf_source_sha256') != {}
            or any(result.get(flag) is not False for flag in flags)
            or result.get('kernel_sha256') != digest(kernel)
            or 'BUILD_LTO=0' not in result['command']
            or 'BTI_BUILD=0' not in result['command']
            or 'MACHINE_CONFIGS=T6020' not in result['command']
            or 'KERNEL_CONFIGS=DEVELOPMENT' not in result['command']
            or any('RDXNU_KERNEL_SUPPORT_ARCHIVE=' in arg for arg in result['command'])):
        raise ValueError('isolated clean T6020 build receipt does not verify')
    data = kernel.read_bytes()
    if b'rdxnu_linux_probe' in data:
        raise ValueError('Linux syscall probe unexpectedly remains in clean kernel')
    return kernel


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--verify-existing', action='store_true',
                        help='refresh the receipt for an already built, pinned clean kernel')
    args = parser.parse_args()
    if RECEIPT.exists() and not args.verify_existing:
        raise ValueError('clean control receipt already exists; refusing overwrite')
    snapshot = prepare_source()
    if not args.verify_existing:
        sys.path.insert(0, str(PROJECT))
        import build_vm_baseline

        build_vm_baseline.XNU = SOURCE
        build_vm_baseline.KERNEL_BUILD_LOCK = WORK / 'kernel-build.lock'
        build_vm_baseline.target_paths = lambda machine: (
            (TARGET_BASE, OUT / 'kernel-build-result.json') if machine == 'T6020'
            else (None, None))
        original_edits = build_vm_baseline.personality_edits

        def require_empty_edits(root, build_args):
            edits = original_edits(root, build_args)
            if edits:
                raise ValueError('clean control requested source personality edits')
            return edits

        build_vm_baseline.personality_edits = require_empty_edits
        sys.argv = [str(PROJECT / 'build_vm_baseline.py'), '--machine', 'T6020',
                    '--configuration', 'DEVELOPMENT', '--no-lto', '--no-bti',
                    '--startup-entry-mode', 'stock']
        build_vm_baseline.main()
        if source_snapshot() != snapshot:
            raise ValueError('isolated source did not return to its pinned snapshot')
    report_path = TARGET / 'build-result.json'
    result = json.loads(report_path.read_text())
    kernel = check_build(result)
    receipt = {'schema': 1, 'state': 'compiled-offline', 'model': 'Mac14,5',
               'board': 'j414cap', 'build': '25F80', 'machine': 'T6020',
               'configuration': 'DEVELOPMENT', 'source_commit': source_revision(),
               'source': str(SOURCE), 'build_report': str(report_path),
               'build_report_sha256': digest(report_path),
               'pinned_source_support_sha256': snapshot,
               'kernel': str(kernel), 'kernel_sha256': digest(kernel),
               'uuid_output': result['uuid_output'],
               'source_build_support_retained': True,
               'svc_elf_arch_init_overlays': False, 'startup_entry_mode': 'stock',
               'lto_disabled': True, 'bti_disabled': True,
               'linked_collection_proven': False,
               'physical_boot_observed': False, 'installed': False}
    RECEIPT.write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps(receipt, indent=2))


if __name__ == '__main__':
    main()
