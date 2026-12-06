#!/usr/bin/env python3
"""Inspect or explicitly stage the pinned native runtime on RDXNU-Test.

The default action is read only. --stage requires root and an already writable
*test* System volume. --stage-with-remount may remount only that exact verified
System volume writable and restores it read only afterward. Both require a
verified Arch root handoff and enough container free space. Neither changes
boot policy. A partial transaction is deliberately not resumed automatically.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True
import physical_runtime_plan as runtime
import physical_volume as volume
import prepare_physical_root as arch


OUT_RECEIPT = volume.OUT / 'physical-runtime-stage.json'
TARGET_RECEIPT = runtime.STUB / 'rdxnu/physical-runtime-stage.json'
CACHE_LOCATION = '/System/Library/dyld'
REQUIRED_DIRECTORIES = ('/dev', '/rdxnu/arch-root')
KNOWN_EXISTING_DIRECTORIES = {'/', '/System', '/System/Library', '/usr'}
COPY_BLOCK = 8 * 1024 * 1024


def source_handoff():
    """Return the independently verified root handoff, or None before deploy."""
    result = arch.inspect()
    if result.get('state') != 'deployed' or result.get('verified') is not True:
        return None
    if arch.HANDOFF_RECEIPT.is_symlink() or not arch.HANDOFF_RECEIPT.is_file():
        raise ValueError('deployed Arch handoff receipt is missing or unsafe')
    receipt_info = arch.HANDOFF_RECEIPT.stat()
    if receipt_info.st_uid != 0 or receipt_info.st_mode & 0o022:
        raise ValueError('deployed Arch handoff receipt must be root-owned and protected')
    receipt = json.loads(arch.HANDOFF_RECEIPT.read_text())
    source = arch.HANDOFF
    if (source.is_symlink() or not source.is_file() or
            receipt.get('destination') != arch.BOOT_HANDOFF or
            result.get('handoff_sha256') != receipt.get('sha256') or
            receipt.get('sha256') != runtime.digest(source)):
        raise ValueError('deployed Arch handoff changed after verification')
    info = source.stat()
    if info.st_uid != 0 or info.st_mode & 0o022:
        raise ValueError('deployed Arch handoff must be root-owned and not group writable')
    return dict(source=str(source), destination=arch.BOOT_HANDOFF,
                size=info.st_size, sha256=receipt['sha256'])


def assets_from(plan, handoff):
    assets = [dict(source=item['source'], destination=item['destination'],
                   size=item['size'], sha256=item['sha256'])
              for item in plan['assets']]
    init = plan['assets'][0]
    assets.append(dict(source=init['receipt_source'],
                       destination=init['receipt_candidate_destination'],
                       size=init['receipt_size'], sha256=init['receipt_sha256']))
    if handoff:
        assets.append(handoff)
    return assets


def directory_status(destination):
    relative = Path(destination.lstrip('/'))
    if not destination.startswith('/') or '..' in relative.parts:
        raise ValueError(f'unsafe required directory: {destination}')
    current = runtime.STUB
    for component in relative.parts:
        current /= component
        if current.is_symlink():
            return 'unsafe-symlink'
        if not current.exists():
            return 'missing'
        if not current.is_dir():
            return 'not-directory'
    info = current.stat()
    if info.st_uid != 0 or stat.S_IMODE(info.st_mode) != 0o755:
        return 'wrong-owner-or-mode'
    return 'verified' if not any(current.iterdir()) else 'not-empty'


def receipt_data(assets):
    return dict(schema=1, state='staged', model=volume.MODEL, build=volume.BUILD,
                target_system_uuid=volume.TEST_SYSTEM,
                target_group_uuid=volume.TEST_GROUP,
                container_uuid=volume.CONTAINER_UUID,
                cache_location=CACHE_LOCATION,
                cache_lookup_boot_proven=False,
                assets=[{key: item[key] for key in ('destination', 'size', 'sha256')}
                        for item in assets],
                directories=[{'path': path, 'mode': '0o755'}
                             for path in REQUIRED_DIRECTORIES],
                runtime_files_staged_and_verified=True,
                physical_process1_observed=False,
                bootable=False)


def encoded(record):
    return (json.dumps(record, indent=2) + '\n').encode('ascii')


def existing_directory_metadata(assets):
    paths = {'/'}
    for asset in assets:
        parts = Path(asset['destination'].lstrip('/')).parts[:-1]
        paths.update('/' + '/'.join(parts[:index]) for index in range(1, len(parts) + 1))
    for directory in REQUIRED_DIRECTORIES:
        parts = Path(directory.lstrip('/')).parts
        paths.update('/' + '/'.join(parts[:index]) for index in range(1, len(parts) + 1))
    found, unexpected = [], []
    for destination in sorted(paths, key=lambda item: (item.count('/'), item)):
        path = runtime.STUB if destination == '/' else runtime.STUB / destination.lstrip('/')
        if path.is_symlink():
            raise ValueError(f'unsafe existing System directory symlink: {destination}')
        if not path.exists():
            continue
        info = path.lstat()
        if not stat.S_ISDIR(info.st_mode):
            raise ValueError(f'non-directory System target parent: {destination}')
        mode = stat.S_IMODE(info.st_mode)
        allowed = ((info.st_uid, info.st_gid, mode) == (0, 0, 0o755) or
                   (destination in KNOWN_EXISTING_DIRECTORIES and
                    (info.st_uid, info.st_gid) == (501, 20) and
                    mode in (0o755, 0o775)))
        if not allowed:
            raise ValueError(f'unexpected System directory owner/mode: {destination}')
        found.append(dict(path=destination, uid=info.st_uid, gid=info.st_gid,
                          mode=oct(mode)))
        if destination not in KNOWN_EXISTING_DIRECTORIES:
            unexpected.append(destination)
    normalizations = [dict(path=item['path'], original_uid=item['uid'],
                           original_gid=item['gid'], original_mode=item['mode'],
                           target_uid=0, target_gid=0, target_mode='0o755')
                      for item in found
                      if (item['uid'], item['gid'], item['mode']) != (0, 0, '0o755')]
    return found, normalizations, unexpected


def receipt_status(expected):
    paths = (OUT_RECEIPT, TARGET_RECEIPT)
    exists = [path.exists() or path.is_symlink() for path in paths]
    if not any(exists):
        return 'absent'
    if not all(exists):
        return 'partial'
    for path in paths:
        if path.is_symlink() or not path.is_file():
            return 'conflict'
        info = path.stat()
        if info.st_uid != 0 or info.st_mode & 0o022:
            return 'conflict'
    data = [path.read_bytes() for path in paths]
    if data[0] != data[1]:
        return 'conflict'
    try:
        actual = json.loads(data[0])
    except json.JSONDecodeError:
        return 'conflict'
    normalizations = actual.pop('normalizations', None)
    if (not isinstance(normalizations, list) or
            any(not isinstance(item, dict) or item.get('path') not in KNOWN_EXISTING_DIRECTORIES
                for item in normalizations) or actual != expected):
        return 'partial' if b'"state": "staging"' in data[0] else 'conflict'
    return 'verified'


def inspect():
    plan = runtime.inspect()  # Exact machine, volume and 25F80 source hashes.
    handoff = source_handoff()
    assets = assets_from(plan, handoff)
    statuses = [runtime.destination_status(item['destination'], item['size'], item['sha256'])
                for item in assets]
    dirs = {path: directory_status(path) for path in REQUIRED_DIRECTORIES}
    parents, normalizations, unexpected = existing_directory_metadata(assets)
    expected = receipt_data(assets) if handoff else None
    receipts = receipt_status(expected) if expected else (
        'absent' if not OUT_RECEIPT.exists() and not TARGET_RECEIPT.exists() else 'partial')
    system = volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
    stageable = (handoff is not None and receipts == 'absent' and
                 all(status == 'missing' for status in statuses) and
                 all(status in {'missing', 'verified'} for status in dirs.values()) and
                 not unexpected and
                 system.get('WritableVolume') is True)
    return dict(schema=1, action='read-only stage plan',
                target_system_volume=str(runtime.STUB),
                target_system_uuid=volume.TEST_SYSTEM,
                target_group_uuid=volume.TEST_GROUP,
                container_uuid=volume.CONTAINER_UUID,
                source_handoff_verified=handoff is not None,
                target_system_writable=system.get('WritableVolume') is True,
                assets=[dict(item, target_status=status) for item, status in zip(assets, statuses)],
                required_directories=dirs,
                existing_parent_directories=parents,
                normalizations=normalizations,
                unexpected_existing_directories=unexpected,
                stage_receipts=receipts,
                bytes_to_copy=sum(item['size'] for item, status in zip(assets, statuses)
                                  if status == 'missing'),
                cache_location=CACHE_LOCATION,
                cache_lookup_boot_proven=False,
                stageable=stageable,
                bootable=False,
                blockers=[message for message in (
                    'verified physical Arch root handoff is absent' if handoff is None else '',
                    'test System volume is mounted read-only' if not system.get('WritableVolume') else '',
                    'a partial or conflicting runtime stage exists'
                    if receipts not in {'absent', 'verified'} else '',
                    'unrecorded runtime staging directories exist' if unexpected and receipts == 'absent' else '',
                    'physical dyld cache lookup, device input and full systemd boot are unproven',
                ) if message])


def open_directory(parts, *, create, root_fd=None):
    """Walk from the exact test mount without following any directory symlink."""
    fd = (os.dup(root_fd) if root_fd is not None else
          os.open(runtime.STUB, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW))
    try:
        root_info = os.fstat(fd)
        if root_info.st_uid != 0 or root_info.st_mode & 0o022:
            raise ValueError('test System root is not root owned and protected')
        for component in parts:
            if component in {'', '.', '..'}:
                raise ValueError('unsafe target path component')
            made = False
            if create:
                try:
                    os.mkdir(component, 0o700, dir_fd=fd)
                    made = True
                except FileExistsError:
                    pass
            next_fd = os.open(component, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                              dir_fd=fd)
            os.close(fd)
            fd = next_fd
            info = os.fstat(fd)
            if info.st_uid != 0 or info.st_mode & 0o022:
                raise ValueError(f'unsafe System target directory: {component}')
            if made:
                os.fchmod(fd, 0o755)
        return fd
    except BaseException:
        os.close(fd)
        raise


def normalize_directories(root_fd, entries):
    """Normalize only recorded stub directories before creating new paths."""
    for item in entries:
        parts = Path(item['path'].lstrip('/')).parts if item['path'] != '/' else ()
        fd = os.dup(root_fd)
        try:
            for component in parts:
                next_fd = os.open(component, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                                  dir_fd=fd)
                os.close(fd)
                fd = next_fd
            info = os.fstat(fd)
            if ((info.st_uid, info.st_gid, oct(stat.S_IMODE(info.st_mode))) !=
                    (item['original_uid'], item['original_gid'], item['original_mode'])):
                raise ValueError(f'System directory changed before normalization: {item["path"]}')
            os.fchown(fd, 0, 0)
            os.fchmod(fd, 0o755)
            os.fsync(fd)
        finally:
            os.close(fd)


def check_required_directory(destination, *, create, root_fd=None):
    parts = Path(destination.lstrip('/')).parts
    fd = open_directory(parts, create=create, root_fd=root_fd)
    try:
        info = os.fstat(fd)
        if info.st_uid != 0 or stat.S_IMODE(info.st_mode) != 0o755:
            raise ValueError(f'wrong required directory owner/mode: {destination}')
        if os.listdir(fd):
            raise ValueError(f'required directory is not empty: {destination}')
        os.fsync(fd)
    finally:
        os.close(fd)


def copy_exclusive(source, destination, size, sha256, *, root_fd=None):
    """Copy one regular asset atomically without replacing a target file."""
    parts = Path(destination.lstrip('/')).parts
    if not destination.startswith('/') or len(parts) < 2 or '..' in parts:
        raise ValueError(f'unsafe target file path: {destination}')
    parent_fd = open_directory(parts[:-1], create=True, root_fd=root_fd)
    temp_name = '.rdxnu-stage-' + uuid.uuid4().hex
    temp_fd = None
    try:
        try:
            os.stat(parts[-1], dir_fd=parent_fd, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            raise ValueError(f'refusing existing runtime destination: {destination}')
        source_fd = os.open(source, os.O_RDONLY | os.O_NOFOLLOW)
        try:
            source_info = os.fstat(source_fd)
            if not stat.S_ISREG(source_info.st_mode) or source_info.st_size != size:
                raise ValueError(f'changed runtime source: {source}')
            temp_fd = os.open(temp_name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                              0o600, dir_fd=parent_fd)
            result = hashlib.sha256()
            copied = 0
            while block := os.read(source_fd, COPY_BLOCK):
                result.update(block)
                copied += len(block)
                view = memoryview(block)
                while view:
                    view = view[os.write(temp_fd, view):]
            if copied != size or result.hexdigest() != sha256:
                raise ValueError(f'changed runtime source while copying: {source}')
            os.fchown(temp_fd, 0, 0)
            os.fchmod(temp_fd, stat.S_IMODE(source_info.st_mode) & 0o755)
            os.fsync(temp_fd)
        finally:
            os.close(source_fd)
        os.close(temp_fd)
        temp_fd = None
        os.link(temp_name, parts[-1], src_dir_fd=parent_fd, dst_dir_fd=parent_fd,
                follow_symlinks=False)
        os.unlink(temp_name, dir_fd=parent_fd)
        os.fsync(parent_fd)
    finally:
        if temp_fd is not None:
            os.close(temp_fd)
        try:
            os.unlink(temp_name, dir_fd=parent_fd)
        except FileNotFoundError:
            pass
        os.close(parent_fd)
    if runtime.destination_status(destination, size, sha256) != 'verified':
        raise ValueError(f'runtime destination changed after copy: {destination}')


def write_repo_record(record):
    if volume.OUT.is_symlink():
        raise ValueError('runtime stage receipt directory is a symlink')
    volume.OUT.mkdir(parents=True, exist_ok=True)
    with OUT_RECEIPT.open('xb') as stream:
        os.fchown(stream.fileno(), 0, 0)
        os.fchmod(stream.fileno(), 0o644)
        stream.write(encoded(record))
        stream.flush()
        os.fsync(stream.fileno())


def replace_repo_record(record):
    temporary = OUT_RECEIPT.with_name(OUT_RECEIPT.name + '.tmp')
    if temporary.exists() or temporary.is_symlink():
        raise ValueError('stale runtime stage receipt transaction')
    with temporary.open('xb') as stream:
        os.fchown(stream.fileno(), 0, 0)
        os.fchmod(stream.fileno(), 0o644)
        stream.write(encoded(record))
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(OUT_RECEIPT)


def stage():
    if os.geteuid() != 0:
        raise PermissionError('physical runtime staging requires root')
    report = inspect()
    if not report['stageable']:
        raise ValueError('physical runtime is not stageable: root handoff, writable test System, or clean target missing')
    assets = [{key: item[key] for key in ('source','destination','size','sha256')}
              for item in report['assets']]
    current = volume.container()
    if current['CapacityFree'] < sum(item['size'] for item in assets) + volume.MIN_FREE:
        raise ValueError('insufficient APFS container free space for runtime and reserve')
    system = volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
    if (not system.get('WritableVolume') or system.get('Sealed') != 'No' or
            system.get('APFSContainerReference') != current['ContainerReference']):
        raise ValueError('isolated test System is not the expected writable unsealed volume')
    # Hold an open mount root throughout staging. It prevents a changed mount
    # path from redirecting later copies underneath /Volumes.
    root_fd = os.open(runtime.STUB, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    if os.fstat(root_fd).st_dev != runtime.STUB.stat().st_dev:
        os.close(root_fd)
        raise ValueError('test System mount changed before staging')
    final = receipt_data(assets)
    final['normalizations'] = report['normalizations']
    intent = dict(final, state='staging', runtime_files_staged_and_verified=False)
    try:
        volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
        write_repo_record(intent)
        normalize_directories(root_fd, report['normalizations'])
        for directory in REQUIRED_DIRECTORIES:
            check_required_directory(directory, create=True, root_fd=root_fd)
        for asset in assets:
            copy_exclusive(**asset, root_fd=root_fd)
        for directory in REQUIRED_DIRECTORIES:
            check_required_directory(directory, create=False, root_fd=root_fd)
        data = encoded(final)
        # The target receipt is committed after all runtime files.
        temporary = volume.OUT / '.physical-runtime-final-receipt'
        if temporary.exists() or temporary.is_symlink():
            raise ValueError('stale target receipt staging file')
        with temporary.open('xb') as stream:
            os.fchown(stream.fileno(), 0, 0)
            os.fchmod(stream.fileno(), 0o644)
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        try:
            copy_exclusive(temporary, '/rdxnu/physical-runtime-stage.json',
                           len(data), hashlib.sha256(data).hexdigest(), root_fd=root_fd)
        finally:
            temporary.unlink(missing_ok=True)
        replace_repo_record(final)
    finally:
        os.close(root_fd)
    verified = inspect()
    if verified['stage_receipts'] != 'verified' or any(
            item['target_status'] != 'verified' for item in verified['assets']):
        raise ValueError('runtime stage receipt or copied asset failed final verification')
    return verified


def system_mount_state():
    """Return the exact isolated System's write state after identity checks."""
    current = volume.container()
    system = volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
    if (system.get('APFSContainerReference') != current['ContainerReference'] or
            system.get('Sealed') != 'No' or
            not isinstance(system.get('WritableVolume'), bool)):
        raise ValueError('RDXNU-Test System identity or seal changed')
    return current, system['WritableVolume']


def verified_system_writable(expected):
    """Recheck the isolated System identity and its actual mount write state."""
    current, writable = system_mount_state()
    if writable is not expected:
        raise ValueError('RDXNU-Test System mount write state changed')
    return current


def remount_system_read_only():
    """Unmount and read-only mount the exact verified test System device."""
    verified_system_writable(True)
    system = volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
    device = system.get('DeviceIdentifier')
    if not isinstance(device, str) or not device.startswith('disk'):
        raise ValueError('test System device identifier is missing')
    # APFS rejects mount -u -r on this volume. Disk Arbitration supports an
    # explicit read-only mount after unmounting the exact verified device.
    subprocess.run(['/usr/sbin/diskutil', 'unmount', str(runtime.STUB)], check=True)
    try:
        subprocess.run(['/usr/sbin/diskutil', 'mount', 'readOnly', device], check=True)
    except BaseException:
        # Restore access to the same test volume if the read-only mount fails.
        subprocess.run(['/usr/sbin/diskutil', 'mount', device], check=True)
        raise
    verified_system_writable(False)


def stage_with_remount():
    """Stage on the exact test System and always attempt to restore read-only."""
    if os.geteuid() != 0:
        raise PermissionError('physical runtime staging and remount require root')
    report = inspect()
    if (not report['source_handoff_verified'] or report['target_system_writable'] or
            report['stage_receipts'] != 'absent' or
            any(item['target_status'] != 'missing' for item in report['assets']) or
            report['unexpected_existing_directories'] or
            any(status not in {'missing', 'verified'}
                for status in report['required_directories'].values())):
        raise ValueError('physical runtime preflight is incomplete or the isolated System is not read-only')
    current = verified_system_writable(False)
    if current['CapacityFree'] < report['bytes_to_copy'] + volume.MIN_FREE:
        raise ValueError('insufficient APFS container free space for runtime and reserve')

    mount = str(runtime.STUB)
    failure = None
    try:
        # Mark this as attempted before invoking mount: it may change state
        # and then report an error. The finally path must still restore RO.
        subprocess.run(['/sbin/mount', '-u', '-w', mount], check=True)
        verified_system_writable(True)
        stage()
    except BaseException as error:
        failure = error
    try:
        _, writable = system_mount_state()
        if writable:
            remount_system_read_only()
    except BaseException as restore_error:
        previous = '' if failure is None else f'; preceding stage error: {failure}'
        raise RuntimeError('failed to restore the isolated RDXNU-Test System read-only' + previous) \
            from restore_error
    if failure is not None:
        raise failure
    result = inspect()
    if result['stage_receipts'] != 'verified' or result['target_system_writable']:
        raise ValueError('runtime stage did not verify after restoring the System read-only')
    return result


def restore_staged_system_read_only():
    """Finish a completed stage if a prior transaction left the test System writable."""
    if os.geteuid() != 0:
        raise PermissionError('physical runtime read-only restore requires root')
    report = inspect()
    if (not report['target_system_writable'] or
            report['stage_receipts'] != 'verified' or
            any(item['target_status'] != 'verified' for item in report['assets'])):
        raise ValueError('verified staged runtime on writable test System is required')
    remount_system_read_only()
    result = inspect()
    if result['stage_receipts'] != 'verified' or result['target_system_writable']:
        raise ValueError('runtime stage did not verify after restoring the System read-only')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--stage', action='store_true',
                        help='explicit root-only copy to an already writable RDXNU-Test System')
    action.add_argument('--stage-with-remount', action='store_true',
                        help='root-only remount of the exact test System, stage, then restore read-only')
    action.add_argument('--restore-read-only', action='store_true',
                        help='root-only read-only restore after a verified completed stage')
    args = parser.parse_args()
    try:
        result = (restore_staged_system_read_only() if args.restore_read_only else
                  stage_with_remount() if args.stage_with_remount else
                  stage() if args.stage else inspect())
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError, PermissionError, RuntimeError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'Physical runtime stage failed: {error}\n')


if __name__ == '__main__':
    main()
