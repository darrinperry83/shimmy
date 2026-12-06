#!/usr/bin/env python3
"""Plan or explicitly stage one immutable Arch attempt on RDXNU-Test Data.

Default is read-only. --stage requires root and a passing physical boot gate,
copies a complete payload into a private temporary directory, verifies every
byte, then publishes it with an exclusive atomic directory rename. This does
not call kmutil, authorize a kernel, change startup policy, or reboot.
"""

import argparse
import ctypes
import errno
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shlex
import stat
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True
import physical_volume as volume
import prepare_physical_boot as boot
import prepare_physical_root as arch_root


RENAME_EXCL = 0x00000004  # macOS sys/stdio.h, renameatx_np(2)
COPY_BLOCK = 8 * 1024 * 1024
NAME_PREFIX = 'rdxnu-arch-attempt-'
TEMP_PREFIX = '.rdxnu-arch-stage-'
FILES = {
    'kernel.development.t6020.kc': 0o644,
    'physical_recovery.sh': 0o644,
    'sha256': 0o755,
    'recovery-target.plist': 0o644,
    'manifest.json': 0o644,
    'payload-receipt.json': 0o644,
}


def digest(path):
    sha = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(COPY_BLOCK), b''):
            sha.update(block)
    return sha.hexdigest()


def payload_name(kernel_uuid):
    if not isinstance(kernel_uuid, str) or len(kernel_uuid) != 36 or any(
            character not in '0123456789ABCDEF-' for character in kernel_uuid):
        raise ValueError('invalid candidate kernel UUID')
    return NAME_PREFIX + kernel_uuid.lower()


def source_files(bundle, gate):
    recovery = gate['recovery_payload_plan']
    fields = recovery['recovery_target_fields']
    manifest = boot.regular(bundle / 'manifest.json').read_bytes()
    plist = plistlib.dumps(fields, fmt=plistlib.FMT_XML, sort_keys=True)
    return {
        'kernel.development.t6020.kc': (bundle / 'kernel.development.t6020.kc', None),
        'physical_recovery.sh': (Path(recovery['recovery_helper_source']), None),
        'sha256': (Path(recovery['sha256_helper_source']), None),
        'recovery-target.plist': (None, plist),
        'manifest.json': (None, manifest),
    }


def source_inventory(bundle, gate):
    sources = source_files(bundle, gate)
    recovery = gate['recovery_payload_plan']
    inventory = {}
    for name, (source, data) in sources.items():
        if source is not None:
            boot.regular(source)
            size = source.stat().st_size
            sha256 = digest(source)
        else:
            size = len(data)
            sha256 = hashlib.sha256(data).hexdigest()
        inventory[name] = {'size': size, 'sha256': sha256,
                           'source': str(source) if source else 'generated'}
    if (inventory['kernel.development.t6020.kc']['sha256'] !=
            recovery['collection_sha256'] or
            inventory['physical_recovery.sh']['sha256'] !=
            recovery['recovery_helper_sha256'] or
            inventory['sha256']['sha256'] != recovery['sha256_helper_sha256']):
        raise ValueError('Recovery payload input changed after physical boot gate')
    runtime_receipt = boot.regular(boot.STAGE_RECEIPT)
    root_receipt = boot.regular(arch_root.HANDOFF_RECEIPT)
    receipt = {
        'schema': 1, 'state': 'staged-for-controlled-attempt',
        'model': volume.MODEL, 'build': volume.BUILD,
        'board': 'j414cap',
        'kernel_uuid': gate['candidate_kernel_uuid'],
        'collection_sha256': gate['candidate_collection_sha256'],
        'native_init_sha256': gate['candidate_native_init_sha256'],
        'target_system_uuid': volume.TEST_SYSTEM,
        'target_group_uuid': volume.TEST_GROUP,
        'data_volume_uuid': volume.TEST_GROUP,
        'container_uuid': volume.CONTAINER_UUID,
        'runtime_stage_receipt_sha256': digest(runtime_receipt),
        'root_handoff_receipt_sha256': digest(root_receipt),
        'files': {name: {'size': item['size'], 'sha256': item['sha256'],
                         'mode': oct(FILES[name])}
                  for name, item in inventory.items()},
        'ready_for_controlled_physical_attempt': True,
        'physical_boot_proven': False,
        'arch_boot_proven': False,
        'bootable': False,
    }
    receipt_data = (json.dumps(receipt, indent=2) + '\n').encode('ascii')
    sources['payload-receipt.json'] = (None, receipt_data)
    inventory['payload-receipt.json'] = {
        'size': len(receipt_data),
        'sha256': hashlib.sha256(receipt_data).hexdigest(),
        'source': 'generated',
    }
    return sources, inventory


def exclusive_rename(parent_fd, old_name, new_name):
    """Publish a directory atomically; RENAME_EXCL forbids replacing one."""
    function = ctypes.CDLL(None, use_errno=True).renameatx_np
    function.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
                         ctypes.c_char_p, ctypes.c_uint)
    function.restype = ctypes.c_int
    result = function(parent_fd, os.fsencode(old_name), parent_fd,
                      os.fsencode(new_name), RENAME_EXCL)
    if result != 0:
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), new_name)


def copy_file(directory_fd, name, source, data, item, mode):
    descriptor = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                         0o600, dir_fd=directory_fd)
    source_fd = None
    try:
        sha = hashlib.sha256()
        count = 0
        if source is None:
            blocks = (data,)
        else:
            source_fd = os.open(source, os.O_RDONLY | os.O_NOFOLLOW)
            source_info = os.fstat(source_fd)
            if not stat.S_ISREG(source_info.st_mode) or source_info.st_size != item['size']:
                raise ValueError(f'payload source changed before copying: {name}')
            blocks = iter(lambda: os.read(source_fd, COPY_BLOCK), b'')
        for block in blocks:
            sha.update(block)
            count += len(block)
            view = memoryview(block)
            while view:
                written = os.write(descriptor, view)
                if written <= 0:
                    raise OSError('short write while staging Recovery payload')
                view = view[written:]
        if count != item['size'] or sha.hexdigest() != item['sha256']:
            raise ValueError(f'payload input changed while copying: {name}')
        os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, mode)
        os.fsync(descriptor)
    finally:
        if source_fd is not None:
            os.close(source_fd)
        os.close(descriptor)


def verify_payload(path, inventory, gate):
    if path.is_symlink() or not path.is_dir():
        raise ValueError('Recovery payload directory is missing or unsafe')
    info = path.stat()
    if info.st_uid != 0 or stat.S_IMODE(info.st_mode) != 0o755:
        raise ValueError('Recovery payload directory owner/mode changed')
    if {item.name for item in path.iterdir()} != set(FILES):
        raise ValueError('Recovery payload has extra or missing files')
    for name, expected in inventory.items():
        file = boot.regular(path / name)
        metadata = file.stat()
        if (metadata.st_uid != 0 or stat.S_IMODE(metadata.st_mode) != FILES[name] or
                metadata.st_size != expected['size'] or digest(file) != expected['sha256']):
            raise ValueError(f'Recovery payload file changed: {name}')
    record = plistlib.loads((path / 'recovery-target.plist').read_bytes())
    if record != gate['recovery_payload_plan']['recovery_target_fields']:
        raise ValueError('Recovery target record changed')
    receipt = json.loads((path / 'payload-receipt.json').read_text())
    if (receipt.get('state') != 'staged-for-controlled-attempt' or
            receipt.get('kernel_uuid') != gate['candidate_kernel_uuid'] or
            receipt.get('collection_sha256') != gate['candidate_collection_sha256'] or
            receipt.get('bootable') is not False):
        raise ValueError('Recovery payload receipt changed')
    return receipt


def command_text(path):
    helper = shlex.quote(str(path / 'physical_recovery.sh'))
    return {
        'inspect': f'/bin/sh {helper} inspect',
        'display_test_group_policy': f'/usr/bin/bputil -d -v {volume.TEST_GROUP}',
        'next_step': 'Stop after read-only inspection; verify test-group sip0 bit 0x2 '
                     'and a current versioned payload before any policy change or configure.',
    }


def inspect(candidate):
    bundle = Path(candidate).absolute()
    gate = boot.inspect(bundle)
    name = payload_name(gate['candidate_kernel_uuid'])
    target = boot.DATA / name
    temp = sorted(item.name for item in boot.DATA.glob(
        TEMP_PREFIX + gate['candidate_kernel_uuid'].lower() + '-*'))
    if target.exists() or target.is_symlink():
        state = 'already-present'
    elif temp:
        state = 'partial-temp-present'
    else:
        state = 'absent'
    inventory = None
    if gate['ready_for_controlled_physical_attempt']:
        _, inventory = source_inventory(bundle, gate)
        if state == 'already-present':
            try:
                verify_payload(target, inventory, gate)
                state = 'verified'
            except (OSError, ValueError, KeyError, json.JSONDecodeError):
                state = 'conflict'
    result = {
        'schema': 1, 'action': 'read-only Recovery payload plan',
        'candidate': str(bundle),
        'target_data_volume': str(boot.DATA),
        'payload_directory': str(target),
        'payload_state': state,
        'temporary_transactions': temp,
        'ready_for_controlled_physical_attempt': gate['ready_for_controlled_physical_attempt'],
        'stageable': gate['ready_for_controlled_physical_attempt'] and state == 'absent',
        'bootable': False,
        'blockers': gate['blockers'] + ([f'payload directory state: {state}']
                                       if state not in {'absent', 'verified'} else []),
    }
    if gate['ready_for_controlled_physical_attempt']:
        result['payload_files'] = inventory
        result['bytes_to_copy'] = sum(item['size'] for item in inventory.values())
        if state == 'absent':
            result['recovery_commands_after_stage'] = command_text(target)
        elif state == 'verified':
            result['recovery_commands'] = command_text(target)
    return result


def stage(candidate):
    if os.geteuid() != 0:
        raise PermissionError('Recovery payload staging requires root')
    bundle = Path(candidate).absolute()
    gate = boot.inspect(bundle)
    if not gate['ready_for_controlled_physical_attempt']:
        raise ValueError('physical boot gate has not passed')
    current = volume.container()
    data_info = volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if (data_info.get('WritableVolume') is not True or
            data_info.get('APFSContainerReference') != current['ContainerReference']):
        raise ValueError('test Data volume is not the expected writable volume')
    report = inspect(bundle)
    if not report['stageable']:
        raise ValueError('Recovery payload target or partial transaction exists')
    sources, inventory = source_inventory(bundle, gate)
    if current['CapacityFree'] < sum(item['size'] for item in inventory.values()) + volume.MIN_FREE:
        raise ValueError('insufficient APFS container space for payload and reserve')
    name = payload_name(gate['candidate_kernel_uuid'])
    temporary = TEMP_PREFIX + gate['candidate_kernel_uuid'].lower() + '-' + uuid.uuid4().hex
    parent_fd = os.open(boot.DATA, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.mkdir(temporary, 0o700, dir_fd=parent_fd)
        directory_fd = os.open(temporary, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                               dir_fd=parent_fd)
        try:
            for filename, (source, data) in sources.items():
                copy_file(directory_fd, filename, source, data,
                          inventory[filename], FILES[filename])
            os.fchmod(directory_fd, 0o755)
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
        verify_payload(boot.DATA / temporary, inventory, gate)
        final_gate = boot.inspect(bundle)
        staged_receipt = json.loads(sources['payload-receipt.json'][1])
        if (final_gate.get('ready_for_controlled_physical_attempt') is not True or
                any(final_gate[key] != gate[key] for key in (
                    'candidate_kernel_uuid', 'candidate_collection_sha256',
                    'candidate_native_init_sha256')) or
                digest(boot.STAGE_RECEIPT) != staged_receipt['runtime_stage_receipt_sha256'] or
                digest(arch_root.HANDOFF_RECEIPT) != staged_receipt['root_handoff_receipt_sha256']):
            raise ValueError('physical boot prerequisites changed during Recovery payload copy')
        volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
        exclusive_rename(parent_fd, temporary, name)
        os.fsync(parent_fd)
    finally:
        os.close(parent_fd)
    target = boot.DATA / name
    receipt = verify_payload(target, inventory, gate)
    return {
        'schema': 1, 'state': 'staged-for-controlled-attempt',
        'payload_directory': str(target),
        'kernel_uuid': receipt['kernel_uuid'],
        'collection_sha256': receipt['collection_sha256'],
        'recovery_commands': command_text(target),
        'physical_boot_proven': False,
        'arch_boot_proven': False,
        'bootable': False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', type=Path, required=True,
                        help='immutable offline T6020 physical bundle to inspect')
    parser.add_argument('--stage', action='store_true',
                        help='explicit root-only publish to verified RDXNU-Test Data')
    args = parser.parse_args()
    try:
        result = stage(args.candidate) if args.stage else inspect(args.candidate)
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'Physical Recovery payload staging failed: {error}\n')


if __name__ == '__main__':
    main()
