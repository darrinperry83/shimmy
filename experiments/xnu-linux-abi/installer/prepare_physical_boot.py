#!/usr/bin/env python3
"""Read-only gate for a controlled physical Arch boot attempt on RDXNU-Test.

This verifies the candidate, target, staged runtime receipt and Arch root
handoff. A passing static gate is permission to prepare a Recovery payload for
an experiment; it is never proof that dyld, APFS, devices or Arch have booted.
No files, APFS volumes or boot policies are changed by this tool.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys

sys.dont_write_bytecode = True
import inspect_physical_target as target_check
import physical_runtime_plan as runtime
import physical_volume as volume
import prepare_physical_root as arch_root


DATA = Path('/Volumes/RDXNU-Test - Data')
STAGE_RECEIPT = volume.OUT / 'physical-runtime-stage.json'
TARGET_STAGE_RECEIPT = runtime.STUB / 'rdxnu/physical-runtime-stage.json'
TARGET_HANDOFF = runtime.STUB / arch_root.BOOT_HANDOFF.lstrip('/')
REQUIRED_DIRS = {'/dev': 0o755, volume.BOOT_MOUNT: 0o755}
RECOVERY_HELPER = Path(__file__).with_name('physical_recovery.sh')
SHA_HELPER = DATA / 'rdxnu-boot/sha256'


def digest(path):
    sha = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(chunk)
    return sha.hexdigest()


def regular(path):
    mode = path.lstat().st_mode
    if not stat.S_ISREG(mode):
        raise ValueError(f'expected a real regular file: {path}')
    return path


def safe_target_path(path):
    """Require the entire path to remain under the actual System mount."""
    try:
        relative = path.relative_to(runtime.STUB)
    except ValueError as error:
        raise ValueError(f'boot target escapes the System volume: {path}') from error
    current = runtime.STUB
    if current.is_symlink() or not current.is_dir():
        raise ValueError('RDXNU-Test System mountpoint is unsafe')
    for part in relative.parts[:-1]:
        current /= part
        if current.is_symlink() or not current.is_dir():
            raise ValueError(f'boot target parent is unsafe: {current}')
    if path.is_symlink():
        raise ValueError(f'boot target is a symlink: {path}')
    return path


def owned_receipt(path):
    regular(path)
    info = path.stat()
    if info.st_uid != 0 or stat.S_IMODE(info.st_mode) != 0o644:
        raise ValueError(f'stage receipt is not root-owned mode 0644: {path}')
    return path.read_bytes()


def verify_bundle(bundle):
    if bundle.is_symlink() or not bundle.is_dir():
        raise ValueError('physical candidate bundle is missing or a symlink')
    data = regular(bundle / 'manifest.json').read_bytes()
    manifest = json.loads(data)
    if (manifest.get('model') != volume.MODEL or manifest.get('board') != 'j414cap' or
            manifest.get('build') != volume.BUILD or
            manifest.get('configuration') != 'DEVELOPMENT_ARM64_T6020' or
            manifest.get('physical_boot_init') is not True or
            manifest.get('stock_collection_entry_count') != 357 or
            manifest.get('bti_enforcement_disabled') is not True or
            manifest.get('installed') is not False or manifest.get('booted') is not False or
            manifest.get('physical_arch_boot_ready') is not False or
            not re.fullmatch(r'[0-9A-F-]{36}', manifest.get('kernel_uuid', '')) or
            not re.fullmatch(r'[0-9a-f]{64}', manifest.get('collection_sha256', '')) or
            not re.fullmatch(r'[0-9a-f]{64}', manifest.get('native_init_sha256', ''))):
        raise ValueError('candidate is not the isolated, unbooted T6020 physical profile')
    files = manifest.get('files')
    if not isinstance(files, list) or len(files) < 3:
        raise ValueError('candidate file inventory is missing')
    inventory = {}
    for item in files:
        relative = Path(item['path'])
        if relative.is_absolute() or '..' in relative.parts or item['path'] in inventory:
            raise ValueError('candidate inventory has an unsafe or duplicate path')
        path = regular(bundle / relative)
        if (path.stat().st_size != item['size'] or
                not re.fullmatch(r'[0-9a-f]{64}', item['sha256']) or
                digest(path) != item['sha256']):
            raise ValueError(f'candidate file changed: {relative}')
        inventory[item['path']] = item
    required = {
        'kernel.development.t6020.kc': manifest['collection_sha256'],
        'bootstrap/sbin/rdxnu-init': manifest['native_init_sha256'],
        'evidence/physical-bootstrap-receipt.json': None,
        'evidence/build-result.json': None,
        'evidence/collection-result.json': None,
    }
    for name, sha in required.items():
        if name not in inventory or (sha is not None and inventory[name]['sha256'] != sha):
            raise ValueError(f'candidate is missing a matching {name}')
    bootstrap = json.loads((bundle / 'evidence/physical-bootstrap-receipt.json').read_text())
    build = json.loads((bundle / 'evidence/build-result.json').read_text())
    linked = json.loads((bundle / 'evidence/collection-result.json').read_text())
    if (bootstrap.get('schema') != 1 or
            bootstrap.get('destination') != '/sbin/rdxnu-init' or
            bootstrap.get('sha256') != manifest['native_init_sha256'] or
            bootstrap.get('host_checks', {}).get('codesign_strict_passed') is not True or
            build.get('physical_boot_experiment') is not True or
            build.get('machine') != 'T6020' or
            linked.get('kernel_uuid') != manifest['kernel_uuid'] or
            linked.get('sha256') != manifest['collection_sha256'] or
            linked.get('custom_entry_count') != 357 or
            linked.get('different_stock_driver_uuids') != []):
        raise ValueError('candidate build, collection and native init receipts disagree')
    subprocess.run(['/usr/bin/codesign', '--verify', '--strict',
                    str(bundle / 'bootstrap/sbin/rdxnu-init')], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    record = bundle / 'physical-target.json'
    regular(record)
    target_record = json.loads(record.read_text())
    if (target_record.get('native_init_sha256') != manifest['native_init_sha256'] or
            target_record.get('physical_arch_boot_ready') is not False):
        raise ValueError('candidate target record is not bound to this native init')
    target = target_check.inspect(record)
    if (target.get('state') != 'matching_stub' or
            target.get('installation_target') != str(runtime.STUB) or
            target.get('target_volume_group') != volume.TEST_GROUP or
            target.get('volume_uuid') != volume.TEST_SYSTEM or
            target.get('booted_target') is not False or
            target.get('candidate_kernel_uuid') != manifest['kernel_uuid']):
        raise ValueError('candidate target is no longer the isolated matching stub')
    return manifest, inventory, target


def expected_assets(runtime_plan, handoff_bytes):
    assets = {item['destination']: (item['size'], item['sha256'])
              for item in runtime_plan['assets']}
    bootstrap = next(item for item in runtime_plan['assets']
                     if item['destination'] == '/sbin/rdxnu-init')
    assets[bootstrap['receipt_candidate_destination']] = (
        bootstrap['receipt_size'], bootstrap['receipt_sha256'])
    assets[arch_root.BOOT_HANDOFF] = (
        len(handoff_bytes), hashlib.sha256(handoff_bytes).hexdigest())
    if len(assets) != 18:
        raise ValueError('runtime/root expected asset set is incomplete')
    return assets


def validate_stage_receipt(receipt, expected, manifest):
    if (receipt.get('schema') != 1 or receipt.get('state') != 'staged' or
            receipt.get('model') != volume.MODEL or receipt.get('build') != volume.BUILD or
            receipt.get('target_system_uuid') != volume.TEST_SYSTEM or
            receipt.get('target_group_uuid') != volume.TEST_GROUP or
            receipt.get('container_uuid') != volume.CONTAINER_UUID or
            receipt.get('cache_location') != '/System/Library/dyld' or
            receipt.get('cache_lookup_boot_proven') is not False or
            receipt.get('runtime_files_staged_and_verified') is not True or
            receipt.get('physical_process1_observed') is not False or
            receipt.get('bootable') is not False):
        raise ValueError('runtime stage receipt is incomplete or belongs to another target')
    actual = {}
    for item in receipt.get('assets', []):
        name = item['destination']
        if name in actual:
            raise ValueError('runtime stage receipt repeats an asset')
        actual[name] = (item['size'], item['sha256'])
    if actual != expected or actual['/sbin/rdxnu-init'][1] != manifest['native_init_sha256']:
        raise ValueError('runtime stage receipt asset set disagrees with candidate/root')
    dirs = receipt.get('directories')
    if (not isinstance(dirs, list) or len(dirs) != len(REQUIRED_DIRS) or
            {item.get('path'): item.get('mode') for item in dirs} !=
            {name: oct(mode) for name, mode in REQUIRED_DIRS.items()}):
        raise ValueError('runtime stage receipt lacks required boot directories')


def verified_target_file(path, expected_bytes):
    safe_target_path(path)
    if not path.is_file() or path.read_bytes() != expected_bytes:
        raise ValueError(f'target boot file is missing or changed: {path}')
    info = path.stat()
    if info.st_uid != 0 or info.st_mode & (stat.S_IWGRP | stat.S_IWOTH):
        raise ValueError(f'target boot file has unsafe owner or permissions: {path}')


def verify_stage(runtime_plan, handoff_bytes, manifest):
    if not STAGE_RECEIPT.exists() or not TARGET_STAGE_RECEIPT.exists():
        return False, 'native runtime stage receipt is missing'
    source_bytes = owned_receipt(STAGE_RECEIPT)
    target_bytes = owned_receipt(safe_target_path(TARGET_STAGE_RECEIPT))
    if source_bytes != target_bytes:
        raise ValueError('runtime stage receipts differ between host and boot System')
    receipt = json.loads(source_bytes)
    validate_stage_receipt(receipt, expected_assets(runtime_plan, handoff_bytes), manifest)
    for item in runtime_plan['assets']:
        if item['target_status'] != 'verified':
            raise ValueError(f"runtime target asset is not verified: {item['destination']}")
    bootstrap = next(item for item in runtime_plan['assets']
                     if item['destination'] == '/sbin/rdxnu-init')
    if bootstrap['receipt_target_status'] != 'verified':
        raise ValueError('bootstrap receipt is not staged on System')
    verified_target_file(TARGET_HANDOFF, handoff_bytes)
    for name, mode in REQUIRED_DIRS.items():
        path = runtime.STUB / name.lstrip('/')
        safe_target_path(path)
        info = path.lstat()
        if (not stat.S_ISDIR(info.st_mode) or info.st_uid != 0 or
                stat.S_IMODE(info.st_mode) != mode):
            raise ValueError(f'boot directory is unsafe: {path}')
        if any(path.iterdir()):
            raise ValueError(f'boot directory is not empty before boot: {path}')
    return True, None


def recovery_plan(bundle, manifest):
    regular(RECOVERY_HELPER)
    regular(SHA_HELPER)
    helper_sha256 = digest(RECOVERY_HELPER)
    legacy_name = 'rdxnu-arch-attempt-' + manifest['kernel_uuid'].lower()
    return {
        'action': 'prepare a separate RDXNU Arch attempt in test Data, then authorize in paired Recovery',
        'payload_directory': str(DATA / legacy_name),
        'revision_payload_directory': str(DATA / (legacy_name + '-h' + helper_sha256)),
        'collection_source': str(bundle / 'kernel.development.t6020.kc'),
        'collection_sha256': manifest['collection_sha256'],
        'recovery_helper_source': str(RECOVERY_HELPER),
        'recovery_helper_sha256': helper_sha256,
        'sha256_helper_source': str(SHA_HELPER),
        'sha256_helper_sha256': digest(SHA_HELPER),
        'recovery_target_fields': {
            'Model': volume.MODEL, 'Board': 'j414cap', 'Build': volume.BUILD,
            'VolumeGroup': volume.TEST_GROUP, 'SystemVolume': volume.TEST_SYSTEM,
            'DataVolume': volume.TEST_GROUP, 'PrimaryGroup': volume.PRIMARY_GROUP,
            'KernelUUID': manifest['kernel_uuid'], 'SHA256': manifest['collection_sha256'],
        },
        'owner_action': 'paired One True Recovery authorization and physical reboot',
        'experiment_only': True,
    }


def inspect(bundle):
    bundle = Path(bundle).absolute()
    manifest, inventory, target = verify_bundle(bundle)
    current = volume.container()
    system = volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
    volume.expected_volume(DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    blockers = []
    system_read_only = system.get('WritableVolume') is False
    if not system_read_only:
        blockers.append('RDXNU-Test System volume is not confirmed read-only')
    runtime_plan = runtime.inspect()
    if runtime_plan['container_uuid'] != current['APFSContainerUUID']:
        raise ValueError('native runtime plan targets a different APFS container')
    missing = runtime_plan['missing_destinations']
    if missing:
        blockers.append(f'{len(missing)} native runtime files are missing on RDXNU-Test')
    if runtime_plan['conflicting_destinations']:
        blockers.append('native runtime target contains conflicting files')
    root_state = arch_root.inspect()
    root_verified = root_state.get('verified') is True
    if not root_verified:
        blockers.append('dedicated APFSX Arch root is not deployed and verified')
    handoff_bytes = None
    if root_verified:
        handoff_bytes = regular(arch_root.HANDOFF).read_bytes()
        handoff = json.loads(regular(arch_root.HANDOFF_RECEIPT).read_text())
        if (hashlib.sha256(handoff_bytes).hexdigest() != handoff.get('sha256') or
                handoff.get('destination') != arch_root.BOOT_HANDOFF or
                handoff.get('volume_uuid') != root_state['volume_uuid'] or
                handoff.get('container_uuid') != volume.CONTAINER_UUID):
            raise ValueError('Arch root handoff receipt changed')
        stage_ok, reason = verify_stage(runtime_plan, handoff_bytes, manifest)
        if not stage_ok:
            blockers.append(reason)
    else:
        if STAGE_RECEIPT.exists():
            blockers.append('runtime stage receipt exists without a verified Arch root')
        else:
            blockers.append('native runtime stage receipt is missing')
    ready = not blockers
    result = {
        'schema': 1, 'candidate': str(bundle),
        'candidate_kernel_uuid': manifest['kernel_uuid'],
        'candidate_collection_sha256': manifest['collection_sha256'],
        'candidate_native_init_sha256': manifest['native_init_sha256'],
        'target_system_uuid': volume.TEST_SYSTEM,
        'target_group_uuid': volume.TEST_GROUP,
        'container_uuid': volume.CONTAINER_UUID,
        'target_state': target['state'],
        'target_system_read_only': system_read_only,
        'runtime_missing_file_count': len(missing),
        'arch_root_verified': root_verified,
        'ready_for_controlled_physical_attempt': ready,
        'physical_boot_proven': False,
        'arch_boot_proven': False,
        'bootable': False,
        'blockers': blockers,
        'physical_gates_still_unproven': [
            'dyld cache lookup and process-1 runtime loading from the test System',
            'native APFS mount and original Arch ELF execution on hardware',
            'early /dev, physical keyboard input, and interactive console',
            'full original Arch systemd and service boot',
        ],
    }
    if ready:
        result['recovery_payload_plan'] = recovery_plan(bundle, manifest)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', type=Path, required=True,
                        help='immutable offline T6020 physical bundle to inspect')
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.candidate), indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'Physical Arch boot gate failed: {error}\n')


if __name__ == '__main__':
    main()
