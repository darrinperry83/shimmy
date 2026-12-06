#!/usr/bin/env python3
"""Inspect or explicitly attempt SF_RESTRICTED on the isolated test dyld cache.

The default action is read-only. --apply is an experimental, root-only metadata
operation on the exact RDXNU-Test System. It never touches LocalPolicy or the
primary macOS volume. macOS may reject SF_RESTRICTED without an entitlement;
that must be treated as a failed attempt, not as proof the cache can boot.
"""

import argparse
import ctypes
import errno
import json
import os
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import sys
import tempfile
import uuid

sys.dont_write_bytecode = True
import physical_runtime_plan as runtime
import physical_volume as volume
import stage_physical_runtime as stage


RESTRICTED = getattr(stat, 'SF_RESTRICTED', 0x00080000)
CACHE_PREFIX = '/System/Library/dyld/'
CACHE_FILES = runtime.PINNED[2:]
EXPECTED_COUNT = 13
PROBE_DIR = Path('/private/tmp')


def cache_inventory():
    """Return only the pinned cache/subcache files, never an arbitrary glob."""
    if len(CACHE_FILES) != EXPECTED_COUNT:
        raise ValueError('pinned arm64e cache file count changed')
    names = set()
    for name, source, destination, _, _ in CACHE_FILES:
        if (name in names or destination != CACHE_PREFIX + name or
                source != runtime.CRYPTEX_DYLD / name):
            raise ValueError('pinned cache destination changed')
        names.add(name)
    return CACHE_FILES


def inspect():
    """Verify the existing runtime receipt and classify every cache flag."""
    staged = stage.inspect()  # Pins all source and target bytes and receipts.
    current, writable = stage.system_mount_state()
    if (staged['target_system_volume'] != str(runtime.STUB) or
            staged['target_system_uuid'] != volume.TEST_SYSTEM or
            staged['target_group_uuid'] != volume.TEST_GROUP or
            staged['container_uuid'] != volume.CONTAINER_UUID or
            staged['stage_receipts'] != 'verified' or
            staged['source_handoff_verified'] is not True or
            staged['target_system_writable'] is not writable or
            any(item['target_status'] != 'verified' for item in staged['assets'])):
        raise ValueError('exact staged physical runtime is not verified')
    root = runtime.STUB.lstat()
    if (not stat.S_ISDIR(root.st_mode) or root.st_uid != 0 or
            root.st_mode & 0o022 or
            current['ContainerReference'] !=
            volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM,
                                   volume.TEST_GROUP)['APFSContainerReference']):
        raise ValueError('isolated test System mount changed')
    staged_assets = {item['destination']: item for item in staged['assets']}
    files = []
    for name, source, destination, size, sha256 in cache_inventory():
        asset = staged_assets.get(destination)
        if (asset is None or asset['size'] != size or
                asset['sha256'] != sha256 or asset['target_status'] != 'verified'):
            raise ValueError(f'staged cache receipt changed: {name}')
        source_info = source.lstat()
        if (not stat.S_ISREG(source_info.st_mode) or source_info.st_uid != 0 or
                source_info.st_size != size or
                not source_info.st_flags & RESTRICTED):
            raise ValueError(f'pinned source cache lacks restricted flag: {name}')
        target = runtime.STUB / destination.lstrip('/')
        target_info = target.lstat()
        target_mode = stat.S_IMODE(source_info.st_mode) & 0o755
        if (not stat.S_ISREG(target_info.st_mode) or target_info.st_uid != 0 or
                target_info.st_gid != 0 or target_info.st_size != size or
                stat.S_IMODE(target_info.st_mode) != target_mode or
                target_info.st_dev != root.st_dev):
            raise ValueError(f'staged cache metadata changed: {name}')
        flags = target_info.st_flags
        status = ('missing-restricted' if flags == 0 else
                  'restricted' if flags == RESTRICTED else 'unexpected-flags')
        files.append(dict(name=name, destination=destination,
                          source_flags=source_info.st_flags,
                          target_flags=flags, status=status,
                          device=target_info.st_dev, inode=target_info.st_ino,
                          size=size, mode=target_mode))
    statuses = {item['status'] for item in files}
    if statuses == {'restricted'}:
        state = 'verified'
    elif statuses == {'missing-restricted'}:
        state = 'writable-unmodified' if writable else 'ready-to-attempt'
    else:
        state = 'partial-or-conflict'
    return dict(schema=1, action='read-only restricted-cache flag plan',
                state=state, target_system_volume=str(runtime.STUB),
                target_system_uuid=volume.TEST_SYSTEM,
                target_group_uuid=volume.TEST_GROUP,
                target_system_writable=writable,
                source_cache_files=EXPECTED_COUNT, files=files,
                ready_to_attempt=state == 'ready-to-attempt',
                policy_changed=False, boot_configured=False,
                note=('All 13 cache flags verify; physical boot remains unproven'
                      if state == 'verified' else
                      'SF_RESTRICTED setting on this APFS volume is unproven; '
                      'macOS may require an Apple entitlement'))


def native_fchflags(fd, flags):
    """Use the fd-bound Darwin syscall; this Python omits os.fchflags."""
    libc = ctypes.CDLL(None, use_errno=True)
    if not hasattr(libc, 'fchflags'):
        raise OSError(errno.ENOSYS, 'fchflags is unavailable')
    operation = libc.fchflags
    operation.argtypes = [ctypes.c_int, ctypes.c_uint]
    operation.restype = ctypes.c_int
    ctypes.set_errno(0)
    if operation(fd, flags) != 0:
        number = ctypes.get_errno()
        raise OSError(number, os.strerror(number))


def set_restricted(fd):
    """Request only SF_RESTRICTED on an already opened exact regular file."""
    before = os.fstat(fd)
    if before.st_flags != 0:
        raise ValueError('cache flags changed before SF_RESTRICTED attempt')
    native_fchflags(fd, before.st_flags | RESTRICTED)
    if os.fstat(fd).st_flags != RESTRICTED:
        raise ValueError('SF_RESTRICTED did not verify after fchflags')


def probe():
    """Test set/clear inside a disposable APFS image, not on a real volume."""
    if os.geteuid() != 0:
        raise PermissionError('SF_RESTRICTED scratch probe requires root')
    volume.machine()
    if PROBE_DIR.is_symlink() or not PROBE_DIR.is_dir():
        raise ValueError('scratch probe directory is missing or unsafe')
    directory = Path(tempfile.mkdtemp(prefix='rdxnu-restricted-probe-',
                                      dir=PROBE_DIR))
    image = directory / 'probe.sparseimage'
    mount = directory / 'mount'
    mount.mkdir(mode=0o700)
    device = None
    attach_attempted = False
    fd = None
    result = dict(schema=1, action='disposable APFS image flag probe',
                  image=str(image), set_succeeded=False, clear_succeeded=False,
                  test_system_changed=False, policy_changed=False)
    try:
        subprocess.run(['/usr/bin/hdiutil', 'create', '-size', '512m',
                        '-fs', 'APFS', '-volname', 'RDXNUFlagProbe',
                        '-type', 'SPARSE', str(image)],
                       check=True, capture_output=True)
        attach_attempted = True
        attached = plistlib.loads(subprocess.check_output([
            '/usr/bin/hdiutil', 'attach', '-plist', '-nobrowse', '-owners', 'on',
            '-mountpoint', str(mount), str(image)]))
        matches = [item for item in attached.get('system-entities', [])
                   if item.get('mount-point') == str(mount)]
        if len(matches) != 1:
            raise ValueError('scratch APFS image did not mount at the expected path')
        device = matches[0].get('dev-entry')
        if not isinstance(device, str) or not re.fullmatch(r'/dev/disk[0-9]+s[0-9]+', device):
            raise ValueError('scratch APFS mounted device is invalid')
        info = volume.diskutil('info', '-plist', str(mount))
        if (info.get('DeviceIdentifier') != device.removeprefix('/dev/') or
                info.get('MountPoint') != str(mount) or
                info.get('FilesystemName') != 'APFS' or
                info.get('WritableVolume') is not True or
                info.get('GlobalPermissionsEnabled') is not True or
                info.get('VolumeName') != 'RDXNUFlagProbe'):
            raise ValueError('scratch APFS mount identity did not verify')
        fd = os.open(mount / 'empty', os.O_RDWR | os.O_CREAT | os.O_EXCL |
                     os.O_NOFOLLOW, 0o600)
        os.fchmod(fd, 0o600)
        os.close(fd)
        fd = None
        # Match the O_RDONLY descriptor used for the staged cache files.
        fd = os.open(mount / 'empty', os.O_RDONLY | os.O_NOFOLLOW)
        before = os.fstat(fd)
        result['scratch_metadata'] = dict(
            uid=before.st_uid, gid=before.st_gid,
            mode=oct(stat.S_IMODE(before.st_mode)),
            size=before.st_size, flags=before.st_flags)
        if (not stat.S_ISREG(before.st_mode) or before.st_size != 0 or
                before.st_uid != 0 or stat.S_IMODE(before.st_mode) != 0o600 or
                before.st_flags != 0):
            raise ValueError('new scratch file has unexpected metadata')
        try:
            set_restricted(fd)
            result['set_succeeded'] = True
        except (OSError, ValueError) as error:
            result['set_error'] = str(error)
        if result['set_succeeded']:
            try:
                native_fchflags(fd, 0)
                result['clear_succeeded'] = os.fstat(fd).st_flags == 0
                if not result['clear_succeeded']:
                    result['clear_error'] = 'flags remained set after clear request'
            except OSError as error:
                result['clear_error'] = str(error)
        result['final_flags'] = os.fstat(fd).st_flags
        result['state'] = ('set-and-cleared' if result['set_succeeded'] and
                           result['clear_succeeded'] else
                           'set-denied' if not result['set_succeeded'] and
                           result['final_flags'] == 0 else 'clear-denied')
    except (OSError, ValueError, KeyError, plistlib.InvalidFileException,
            subprocess.CalledProcessError) as error:
        result['state'] = 'inconclusive'
        result['error'] = str(error)
    finally:
        if fd is not None:
            os.close(fd)
        if device is not None:
            try:
                subprocess.run(['/usr/bin/hdiutil', 'detach', device],
                               check=True, capture_output=True)
                result['detached'] = not os.path.ismount(mount)
            except subprocess.CalledProcessError as error:
                result['detached'] = False
                result['detach_error'] = str(error)
        elif attach_attempted:
            # A failed/malformed attach can still leave a device elsewhere.
            # Never delete its backing image without a verified detach.
            result['detached'] = False
            result['detach_error'] = 'attachment outcome unknown; inspect retained image'
        else:
            result['detached'] = not os.path.ismount(mount)
        if result['detached']:
            try:
                if image.exists():
                    image.unlink()
                mount.rmdir()
                directory.rmdir()
                result['image_removed'] = True
            except OSError as error:
                result['image_removed'] = False
                result['cleanup_error'] = str(error)
        else:
            result['image_removed'] = False
        if not result['image_removed']:
            result['retained_directory'] = str(directory)
    return result


def open_targets(report):
    """Pin all thirteen target inodes before changing any flag."""
    root_fd = os.open(runtime.STUB, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    files = []
    try:
        root_info = os.fstat(root_fd)
        if (root_info.st_dev != runtime.STUB.stat().st_dev or
                root_info.st_uid != 0 or root_info.st_mode & 0o022):
            raise ValueError('test System mount changed before opening cache')
        for item in report['files']:
            parts = Path(item['destination'].lstrip('/')).parts
            parent_fd = stage.open_directory(parts[:-1], create=False,
                                             root_fd=root_fd)
            try:
                fd = os.open(parts[-1], os.O_RDONLY | os.O_NOFOLLOW,
                             dir_fd=parent_fd)
            finally:
                os.close(parent_fd)
            files.append((fd, item))
            info = os.fstat(fd)
            if (not stat.S_ISREG(info.st_mode) or
                    (info.st_dev, info.st_ino, info.st_size,
                     info.st_uid, info.st_gid, stat.S_IMODE(info.st_mode),
                     info.st_flags) !=
                    (item['device'], item['inode'], item['size'],
                     0, 0, item['mode'], 0)):
                raise ValueError(f'cache inode changed: {item["name"]}')
        volume.expected_volume(runtime.STUB, volume.TEST_SYSTEM,
                               volume.TEST_GROUP)
        return files
    except BaseException:
        for fd, _ in files:
            os.close(fd)
        raise
    finally:
        os.close(root_fd)


def rollback_changed(opened):
    """Best-effort clear only flags changed on the pinned, opened cache inodes."""
    cleared = 0
    failures = []
    for fd, item in reversed(opened):
        try:
            info = os.fstat(fd)
            if (not stat.S_ISREG(info.st_mode) or
                    (info.st_dev, info.st_ino, info.st_size,
                     info.st_uid, info.st_gid, stat.S_IMODE(info.st_mode)) !=
                    (item['device'], item['inode'], item['size'],
                     0, 0, item['mode'])):
                raise ValueError('opened cache inode changed')
            if info.st_flags == 0:
                continue
            if info.st_flags != RESTRICTED:
                raise ValueError(f'unexpected cache flags: {info.st_flags:#x}')
            native_fchflags(fd, 0)
            if os.fstat(fd).st_flags != 0:
                raise ValueError('SF_RESTRICTED remained set after rollback')
            cleared += 1
        except BaseException as error:
            failures.append(f'{item["name"]}: {error}')
    return cleared, failures


def apply():
    """Attempt flags, then restore the exact test System read-only on all paths."""
    if os.geteuid() != 0:
        raise PermissionError('restricted cache flag attempt requires root')
    before = inspect()
    if before['state'] == 'verified' and not before['target_system_writable']:
        return before
    if before['state'] != 'ready-to-attempt':
        raise ValueError('cache flags or test System mount are not in the exact '
                         'read-only starting state')
    stage.verified_system_writable(False)
    mounted = False
    failure = None
    changed = 0
    rolled_back = 0
    rollback_failures = []
    opened = []
    try:
        # The mount may change state before returning an error; inspect in finally.
        mounted = True
        subprocess.run(['/sbin/mount', '-u', '-w', str(runtime.STUB)], check=True)
        stage.verified_system_writable(True)
        writable = inspect()
        if (writable['state'] != 'writable-unmodified' or
                [(item['device'], item['inode']) for item in writable['files']] !=
                [(item['device'], item['inode']) for item in before['files']]):
            raise ValueError('cache or test mount changed during remount')
        opened = open_targets(before)
        for fd, item in opened:
            set_restricted(fd)
            changed += 1
        check = inspect()
        if check['state'] != 'verified' or not check['target_system_writable']:
            raise ValueError('cache flags did not verify while mounted writable')
    except BaseException as error:
        failure = error
        if opened:
            rolled_back, rollback_failures = rollback_changed(opened)
            if not rollback_failures:
                try:
                    check = inspect()
                    if (check['state'] != 'writable-unmodified' or
                            not check['target_system_writable']):
                        raise ValueError('cache flags did not verify cleared')
                except BaseException as verify_error:
                    rollback_failures.append(f'post-rollback check: {verify_error}')
    finally:
        for fd, item in opened:
            try:
                os.close(fd)
            except OSError as close_error:
                rollback_failures.append(f'{item["name"]} close: {close_error}')
    try:
        if mounted:
            _, writable = stage.system_mount_state()
            if writable:
                stage.remount_system_read_only()
    except BaseException as restore_error:
        previous = '' if failure is None else f'; preceding error: {failure}'
        if rollback_failures:
            previous += '; rollback incomplete: ' + '; '.join(rollback_failures)
        raise RuntimeError('failed to restore isolated test System read-only'
                           + previous) from restore_error
    if failure is not None:
        rollback = ('rollback incomplete: ' + '; '.join(rollback_failures)
                    if rollback_failures else
                    f'rollback verified ({rolled_back} flags cleared)')
        raise RuntimeError(f'SF_RESTRICTED attempt failed after {changed}/'
                           f'{EXPECTED_COUNT} files; {rollback}; '
                           f'test System restored read-only: {failure}') from failure
    if rollback_failures:
        raise RuntimeError('cache file descriptors failed to close cleanly; '
                           'test System restored read-only: ' +
                           '; '.join(rollback_failures))
    result = inspect()
    if result['state'] != 'verified' or result['target_system_writable']:
        raise ValueError('cache flags or read-only System did not verify')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument('--apply', action='store_true',
                         help='experimental root-only test-System attempt; '
                              'may be denied without an Apple entitlement')
    actions.add_argument('--probe', action='store_true',
                         help='root-only set/clear probe on a disposable APFS image')
    args = parser.parse_args()
    try:
        report = probe() if args.probe else apply() if args.apply else inspect()
        print(json.dumps(report, indent=2))
    except (OSError, ValueError, KeyError, TypeError, RuntimeError,
            PermissionError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Restricted cache flag check failed: {error}\n')


if __name__ == '__main__':
    main()
