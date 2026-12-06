#!/usr/bin/env python3
"""Temporarily add verbose boot output on the recorded physical Mac.

The default command is a read-only plan. ``--enable`` and ``--restore`` are
root-only, preserve the existing global NVRAM boot arguments byte-for-byte,
and never touch LocalPolicy, the startup selection, or any boot object.
The private receipt is needed to restore the exact earlier value after a test.
"""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import stat
import subprocess
import sys

sys.dont_write_bytecode = True
import physical_volume as volume


RECEIPT = volume.OUT / 'verbose-boot-args.json'
NVRAM = '/usr/sbin/nvram'
SCHEMA = 1
MAX_VALUE = 1024


def read_boot_args():
    """Return the exact boot-args value or None if the NVRAM key is absent."""
    data = subprocess.check_output([NVRAM, '-p'])
    values = [line.split(b'\t', 1)[1] for line in data.splitlines()
              if line.startswith(b'boot-args\t')]
    if len(values) > 1:
        raise ValueError('multiple boot-args NVRAM entries')
    if not values:
        return None
    try:
        value = values[0].decode('utf-8')
    except UnicodeDecodeError as error:
        raise ValueError('boot-args is not UTF-8 text') from error
    validate_value(value)
    return value


def validate_value(value):
    if (not isinstance(value, str) or len(value.encode('utf-8')) > MAX_VALUE or
            any(character in value for character in ('\x00', '\n', '\r', '\t'))):
        raise ValueError('unsafe boot-args value')


def has_verbose(value):
    return value is not None and '-v' in value.split()


def with_verbose(value):
    """Append one whitespace-delimited -v without rewriting any old tokens."""
    if value is None or value == '':
        return '-v'
    validate_value(value)
    if has_verbose(value):
        raise ValueError('verbose boot argument already exists')
    result = value + ('' if value[-1].isspace() else ' ') + '-v'
    validate_value(result)
    return result


def write_boot_args(value):
    """Set or delete only the global boot-args key using argv, never a shell."""
    if value is None:
        subprocess.run([NVRAM, '-d', 'boot-args'], check=True)
    else:
        validate_value(value)
        subprocess.run([NVRAM, 'boot-args=' + value], check=True)


def _receipt_bytes(original, modified):
    return (json.dumps({
        'schema': SCHEMA,
        'model': volume.MODEL,
        'build': volume.BUILD,
        'test_group_uuid': volume.TEST_GROUP,
        'container_uuid': volume.CONTAINER_UUID,
        'created_utc': datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
        'original': original,
        'modified': modified,
    }, sort_keys=True, indent=2) + '\n').encode('utf-8')


def _safe_parent():
    parent = RECEIPT.parent
    if parent.is_symlink() or parent.parent.is_symlink():
        raise ValueError('verbose receipt directory is a symlink')
    parent.mkdir(parents=True, exist_ok=True)
    if not parent.is_dir():
        raise ValueError('verbose receipt directory is unavailable')
    return parent


def _read_receipt():
    try:
        info = RECEIPT.lstat()
    except FileNotFoundError:
        return None
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or
            stat.S_IMODE(info.st_mode) != 0o600):
        raise ValueError('verbose receipt owner, mode, or type changed')
    fd = os.open(RECEIPT, os.O_RDONLY | os.O_NOFOLLOW)
    try:
        opened = os.fstat(fd)
        if (opened.st_dev, opened.st_ino) != (info.st_dev, info.st_ino):
            raise ValueError('verbose receipt changed while opening')
        raw = os.read(fd, 4097)
    finally:
        os.close(fd)
    if len(raw) > 4096:
        raise ValueError('verbose receipt is too large')
    try:
        record = json.loads(raw)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError('verbose receipt is invalid JSON') from error
    if (not isinstance(record, dict) or record.get('schema') != SCHEMA or
            record.get('model') != volume.MODEL or
            record.get('build') != volume.BUILD or
            record.get('test_group_uuid') != volume.TEST_GROUP or
            record.get('container_uuid') != volume.CONTAINER_UUID or
            set(record) != {'schema', 'model', 'build', 'test_group_uuid',
                            'container_uuid', 'created_utc', 'original', 'modified'}):
        raise ValueError('verbose receipt is for a different experiment')
    original, modified = record['original'], record['modified']
    if original is not None:
        validate_value(original)
    if modified != with_verbose(original):
        raise ValueError('verbose receipt modified value is inconsistent')
    return record


def _write_receipt(original, modified):
    parent = _safe_parent()
    data = _receipt_bytes(original, modified)
    fd = os.open(RECEIPT, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                 0o600)
    try:
        os.fchown(fd, 0, 0)
        os.fchmod(fd, 0o600)
        with os.fdopen(fd, 'wb', closefd=False) as stream:
            stream.write(data)
            stream.flush()
            os.fsync(fd)
    finally:
        os.close(fd)
    directory_fd = os.open(parent, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(directory_fd)
    finally:
        os.close(directory_fd)
    return _read_receipt()


def _delete_receipt():
    info = RECEIPT.lstat()
    record = _read_receipt()
    current = RECEIPT.lstat()
    if (info.st_dev, info.st_ino) != (current.st_dev, current.st_ino):
        raise ValueError('verbose receipt changed before deletion')
    RECEIPT.unlink()
    return record


def plan():
    """Read-only view of the exact Mac, boot arguments, and restore state."""
    volume.container()
    value = read_boot_args()
    try:
        record = _read_receipt()
    except PermissionError:
        # A user can inspect NVRAM without reading the root-only restore
        # receipt. Leave all mutation readiness false until root verifies it.
        state = 'receipt-requires-root'
        receipt_present = True
    else:
        receipt_present = record is not None
        if record is None:
            state = 'preexisting-verbose' if has_verbose(value) else 'ready-to-enable'
        elif value == record['modified']:
            state = 'enabled-by-this-tool'
        elif value == record['original']:
            state = 'receipt-created-before-nvram-change'
        else:
            state = 'conflict'
    return {
        'schema': SCHEMA,
        'state': state,
        'current_boot_args': value,
        'test_group_uuid': volume.TEST_GROUP,
        'receipt': str(RECEIPT) if receipt_present else None,
        'ready_to_enable': state == 'ready-to-enable',
        'ready_to_restore': state == 'enabled-by-this-tool',
        'policy_changed': False,
        'startup_selection_changed': False,
        'boot_object_changed': False,
    }


def enable():
    if os.geteuid() != 0:
        raise PermissionError('enabling verbose boot requires root')
    before = plan()
    if before['state'] != 'ready-to-enable':
        raise ValueError(f'cannot enable verbose boot: {before["state"]}')
    original = before['current_boot_args']
    modified = with_verbose(original)
    _write_receipt(original, modified)
    if read_boot_args() != original:
        raise ValueError('boot-args changed before verbose write')
    write_boot_args(modified)
    after = plan()
    if after['state'] != 'enabled-by-this-tool':
        raise ValueError('verbose boot-args did not verify after NVRAM write')
    return after


def restore():
    if os.geteuid() != 0:
        raise PermissionError('restoring boot arguments requires root')
    before = plan()
    if before['state'] not in {'enabled-by-this-tool',
                               'receipt-created-before-nvram-change'}:
        raise ValueError(f'cannot restore boot arguments: {before["state"]}')
    record = _read_receipt()
    if before['state'] == 'enabled-by-this-tool':
        if read_boot_args() != record['modified']:
            raise ValueError('boot-args changed before restore')
        write_boot_args(record['original'])
    if read_boot_args() != record['original']:
        raise ValueError('original boot-args did not verify after restore')
    _delete_receipt()
    after = plan()
    if after['state'] not in {'ready-to-enable', 'preexisting-verbose'}:
        raise ValueError('verbose receipt remained after restore')
    return after


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--enable', action='store_true')
    action.add_argument('--restore', action='store_true')
    args = parser.parse_args()
    try:
        result = enable() if args.enable else restore() if args.restore else plan()
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, PermissionError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Verbose boot argument operation failed: {error}\n')


if __name__ == '__main__':
    main()
