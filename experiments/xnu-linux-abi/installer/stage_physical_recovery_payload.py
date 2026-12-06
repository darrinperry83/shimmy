#!/usr/bin/env python3
"""Plan or explicitly stage one immutable Arch attempt on RDXNU-Test Data.

Default is read-only. --stage requires root and a passing physical boot gate,
copies a complete payload into a private temporary directory, verifies every
byte, then publishes it with an exclusive atomic directory rename. This does
not call kmutil, authorize a kernel, change startup policy, or reboot.
--stage-revision preserves an earlier frozen payload, publishes a new helper
revision under its full SHA-256, then switches only the verified diagnostic
shortcut after the new payload verifies.
"""

import argparse
import ctypes
import errno
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shlex
import stat
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True
import physical_volume as volume
import physical_runtime_plan as runtime
import prepare_physical_boot as boot
import prepare_physical_root as arch_root
import recovery_install_wrapper as install_wrapper


RENAME_EXCL = 0x00000004  # macOS sys/stdio.h, renameatx_np(2)
COPY_BLOCK = 8 * 1024 * 1024
NAME_PREFIX = 'rdxnu-arch-attempt-'
TEMP_PREFIX = '.rdxnu-arch-stage-'
SHORTCUT_NAME = 'go'
SHORTCUT_TEMP_PREFIX = '.rdxnu-check-'
SHORTCUT_MODE = 0o755
VOLUMES = Path('/Volumes')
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


def payload_name(kernel_uuid, helper_sha256=None):
    if not isinstance(kernel_uuid, str) or len(kernel_uuid) != 36 or any(
            character not in '0123456789ABCDEF-' for character in kernel_uuid):
        raise ValueError('invalid candidate kernel UUID')
    try:
        if str(uuid.UUID(kernel_uuid)).upper() != kernel_uuid:
            raise ValueError('noncanonical candidate kernel UUID')
    except ValueError as error:
        raise ValueError('invalid candidate kernel UUID') from error
    name = NAME_PREFIX + kernel_uuid.lower()
    if helper_sha256 is not None:
        if (not isinstance(helper_sha256, str) or len(helper_sha256) != 64 or
                any(character not in '0123456789abcdef' for character in helper_sha256)):
            raise ValueError('invalid Recovery helper SHA-256 for revision name')
        name += '-h' + helper_sha256
    return name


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


def verify_frozen_payload(path, bundle, gate):
    """Verify an already staged payload against its own immutable receipt.

    This deliberately does not compare the old staged helper with the current
    repository source. That comparison is the separate source-readiness gate.
    """
    if path.is_symlink() or not path.is_dir():
        raise ValueError('frozen Recovery payload directory is missing or unsafe')
    metadata = path.stat()
    if metadata.st_uid != 0 or stat.S_IMODE(metadata.st_mode) != 0o755:
        raise ValueError('frozen Recovery payload directory owner/mode changed')
    if {item.name for item in path.iterdir()} != set(FILES):
        raise ValueError('frozen Recovery payload file set changed')
    receipt_path = boot.regular(path / 'payload-receipt.json')
    receipt_info = receipt_path.stat()
    if (receipt_info.st_uid != 0 or
            stat.S_IMODE(receipt_info.st_mode) != FILES['payload-receipt.json']):
        raise ValueError('frozen Recovery receipt owner/mode changed')
    receipt = json.loads(receipt_path.read_text())
    if (receipt.get('schema') != 1 or
            receipt.get('state') != 'staged-for-controlled-attempt' or
            receipt.get('model') != volume.MODEL or
            receipt.get('build') != volume.BUILD or
            receipt.get('board') != 'j414cap' or
            receipt.get('kernel_uuid') != gate['candidate_kernel_uuid'] or
            receipt.get('collection_sha256') != gate['candidate_collection_sha256'] or
            receipt.get('native_init_sha256') != gate['candidate_native_init_sha256'] or
            receipt.get('target_system_uuid') != volume.TEST_SYSTEM or
            receipt.get('target_group_uuid') != volume.TEST_GROUP or
            receipt.get('data_volume_uuid') != volume.TEST_GROUP or
            receipt.get('container_uuid') != volume.CONTAINER_UUID or
            receipt.get('bootable') is not False or
            set(receipt.get('files', {})) != set(FILES) - {'payload-receipt.json'}):
        raise ValueError('frozen Recovery receipt does not match the exact candidate')
    for name, expected in receipt['files'].items():
        file = boot.regular(path / name)
        info = file.stat()
        if (info.st_uid != 0 or stat.S_IMODE(info.st_mode) != FILES[name] or
                info.st_size != expected['size'] or digest(file) != expected['sha256']):
            raise ValueError(f'frozen Recovery payload file changed: {name}')
    if (receipt['files']['kernel.development.t6020.kc']['sha256'] !=
            gate['candidate_collection_sha256'] or
            receipt['files']['manifest.json']['sha256'] !=
            digest(boot.regular(bundle / 'manifest.json')) or
            digest(boot.regular(boot.STAGE_RECEIPT)) !=
            receipt['runtime_stage_receipt_sha256'] or
            digest(boot.regular(arch_root.HANDOFF_RECEIPT)) !=
            receipt['root_handoff_receipt_sha256']):
        raise ValueError('frozen Recovery payload no longer matches its staged inputs')
    return receipt, digest(receipt_path)


def cache_names():
    """Bind the generated check to the thirteen pinned runtime destinations."""
    files = runtime.PINNED[2:]
    names = []
    if len(files) != 13:
        raise ValueError('pinned dyld cache file count changed')
    for name, _, destination, _, _ in files:
        if (not re.fullmatch(r'dyld_shared_cache_arm64e(?:\.[0-9]{2}'
                             r'(?:\.(?:dylddata|dyldreadonly|dyldlinkedit))?)?', name) or
                destination != '/System/Library/dyld/' + name or name in names):
            raise ValueError('pinned dyld cache destination changed')
        names.append(name)
    return names


def shortcut_bytes(payload, receipt_sha256, helper_sha256, tool_sha256, *, version=3):
    """Render a self-checking Recovery command for one immutable payload.

    Version 1 is kept byte-for-byte for a verified migration of the first
    published shortcut. Version 2 saves a nonsecret, macOS-readable report.
    Version 3 also accepts a fully restricted dyld cache as the access gate.
    """
    hashes = (receipt_sha256, helper_sha256, tool_sha256)
    if any(len(value) != 64 or any(
            character not in '0123456789abcdef' for character in value)
            for value in hashes):
        raise ValueError('unsafe Recovery shortcut input')
    try:
        if not isinstance(payload, str) or not payload.startswith(NAME_PREFIX):
            raise ValueError('unsafe name')
        kernel = str(uuid.UUID(payload[len(NAME_PREFIX):len(NAME_PREFIX) + 36])).upper()
        legacy = payload_name(kernel)
        revision = payload_name(kernel, helper_sha256)
    except (AttributeError, ValueError) as error:
        raise ValueError('unsafe Recovery shortcut payload name') from error
    if (payload != legacy and (version == 1 or payload != revision)):
        raise ValueError('unsafe Recovery shortcut payload name')
    script = r'''#!/bin/sh
# Generated read-only RDXNU Recovery check. Never authorizes or configures boot.
set -eu
fail() { printf 'RDXNU_CHECK_FAIL %s\n' "$*" >&2; exit 2; }
data=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || fail 'Data path is unavailable'
case "$data" in /Volumes/*) ;; *) fail 'Run from the mounted RDXNU-Test Data volume' ;; esac
info=$(/usr/sbin/diskutil info -plist "$data") || fail 'Data volume is unavailable'
field() { printf '%s\n' "$1" | /usr/bin/plutil -extract "$2" raw - 2>/dev/null; }
[ "$(field "$info" VolumeUUID)" = '__GROUP__' ] || fail 'Wrong Data volume UUID'
[ "$(field "$info" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong Data volume group'
[ "$(field "$info" MountPoint)" = "$data" ] || fail 'Data mount path changed'
container=$(field "$info" APFSContainerReference) || fail 'Data container unavailable'
system=$(/usr/sbin/diskutil info -plist '__SYSTEM__') || fail 'Test System unavailable'
[ "$(field "$system" VolumeUUID)" = '__SYSTEM__' ] || fail 'Wrong test System UUID'
[ "$(field "$system" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong test System group'
[ "$(field "$system" APFSContainerReference)" = "$container" ] || fail 'Test volumes are in different containers'
container_info=$(/usr/sbin/diskutil apfs list -plist "$container") || fail 'Container unavailable'
[ "$(field "$container_info" Containers.0.APFSContainerUUID)" = '__CONTAINER__' ] || fail 'Wrong APFS container'
payload=$data/__PAYLOAD__
[ -d "$payload" ] && [ ! -L "$payload" ] || fail 'Staged payload is missing or unsafe'
[ -f "$payload/payload-receipt.json" ] && [ ! -L "$payload/payload-receipt.json" ] || fail 'Payload receipt is unsafe'
[ -f "$payload/sha256" ] && [ ! -L "$payload/sha256" ] || fail 'Payload SHA-256 helper is unsafe'
[ -f "$payload/physical_recovery.sh" ] && [ ! -L "$payload/physical_recovery.sh" ] || fail 'Payload inspector is unsafe'
[ "$("$payload/sha256" "$payload/sha256")" = '__TOOL_SHA__' ] || fail 'Payload SHA-256 helper changed'
[ "$("$payload/sha256" "$payload/payload-receipt.json")" = '__RECEIPT_SHA__' ] || fail 'Payload receipt changed'
[ "$("$payload/sha256" "$payload/physical_recovery.sh")" = '__HELPER_SHA__' ] || fail 'Payload inspector changed'
if policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1); then
    :
else
    printf '%s\n' "${policy-}"
    fail 'Policy display failed'
fi
printf '%s\n' "$policy" | /usr/bin/grep -E 'OS Pairing Status|Security Mode:|SIP Status:|one true recoveryOS' || :
paired=no
if printf '%s\n' "$policy" | /usr/bin/grep -Eqi 'one true recoveryOS' &&
   printf '%s\n' "$policy" | /usr/bin/grep -Eqi 'OS Pairing Status[[:space:]]*:[[:space:]]*Paired([[:space:]]|$)'; then
    paired=yes
fi
sip0=$(printf '%s\n' "$policy" | /usr/bin/sed -nE 's/^[[:space:]]*SIP Status:.*\(sip0\):[[:space:]]*([[:xdigit:]]+)[[:space:]]*$/\1/p')
sip_fs=no
case "$sip0" in
    ''|*[!0123456789abcdefABCDEF]*) ;;
    *) if [ "${#sip0}" -le 16 ] && [ "$((0x$sip0 & 2))" -eq 2 ]; then sip_fs=yes; fi ;;
esac
printf 'RDXNU_CHECK pairing=%s sip_fs_bit_0x2=%s\n' "$paired" "$sip_fs"
inspector=fail
if /bin/sh "$payload/physical_recovery.sh" inspect; then inspector=pass; fi
printf 'RDXNU_CHECK staged_inspect=%s configure_not_run=1\n' "$inspector"
[ "$paired" = yes ] && [ "$sip_fs" = yes ] && [ "$inspector" = pass ] || exit 3
'''
    for old, new in (('__GROUP__', volume.TEST_GROUP),
                     ('__SYSTEM__', volume.TEST_SYSTEM),
                     ('__CONTAINER__', volume.CONTAINER_UUID),
                     ('__PAYLOAD__', payload),
                     ('__RECEIPT_SHA__', receipt_sha256),
                     ('__HELPER_SHA__', helper_sha256),
                     ('__TOOL_SHA__', tool_sha256)):
        script = script.replace(old, new)
    if version == 1:
        return script.encode('ascii')
    if version not in {2, 3}:
        raise ValueError('unsupported Recovery shortcut version')
    script = script.replace(
        '# Generated read-only RDXNU Recovery check. Never authorizes or configures boot.',
        '# Generated diagnostic. Only writes a report on test Data; never changes boot policy.',
        1)
    script = script.replace(
        'set -eu\n',
        "set -eu\nprintf '%s\\n' 'RDXNU_CHECK diagnostic_only=1 arch_candidate_installed_by_go=0'\n",
        1)
    old_tail = r'''printf 'RDXNU_CHECK staged_inspect=%s configure_not_run=1\n' "$inspector"
[ "$paired" = yes ] && [ "$sip_fs" = yes ] && [ "$inspector" = pass ] || exit 3
'''
    new_tail = r'''printf 'RDXNU_CHECK staged_inspect=%s configure_not_run=1\n' "$inspector"
stamp=$(/bin/date -u '+%Y%m%dT%H%M%SZ' 2>/dev/null || printf unavailable)
report="$data/.rdxnu-recovery-check.$stamp.$$"
if (umask 022; set -C; printf 'captured_utc=%s\npairing=%s\nsip_fs_bit_0x2=%s\nstaged_inspect=%s\narch_candidate_installed_by_go=no\n' \
        "$stamp" "$paired" "$sip_fs" "$inspector" > "$report") 2>/dev/null; then
    printf 'RDXNU_CHECK report_saved=%s\n' "$report"
else
    printf '%s\n' 'RDXNU_CHECK report_save_failed=1 (Data may be read-only)'
fi
printf '%s\n' \
    'RDXNU_STOP: go only inspected Recovery. It did not install or authorize the Arch kernel.' \
    'RDXNU_STOP: Do not boot RDXNU-Test on this check alone. Return to Macintosh HD.'
[ "$paired" = yes ] && [ "$sip_fs" = yes ] && [ "$inspector" = pass ] || exit 3
'''
    if script.count(old_tail) != 1:
        raise ValueError('Recovery shortcut template changed unexpectedly')
    script = script.replace(old_tail, new_tail, 1)
    if version == 2:
        return script.encode('ascii')

    names = ' '.join(cache_names())
    cache_check = r'''cache_restricted=no
system_mount=$(field "$system" MountPoint 2>/dev/null || :)
cache_restricted_on_system() {
    root=$1
    case "$root" in /Volumes/*) ;; *) return 1 ;; esac
    [ -d "$root" ] && [ ! -L "$root" ] || return 1
    for directory in "$root/System" "$root/System/Library" "$root/System/Library/dyld"; do
        [ -d "$directory" ] && [ ! -L "$directory" ] || return 1
    done
    root_device=$(/usr/bin/stat -f '%d' "$root" 2>/dev/null) || return 1
    case "$root_device" in ''|*[!0-9]*) return 1 ;; esac
    for name in __CACHE_NAMES__; do
        file=$root/System/Library/dyld/$name
        [ -f "$file" ] && [ ! -L "$file" ] || return 1
        owner=$(/usr/bin/stat -f '%u' "$file" 2>/dev/null) || return 1
        group_owner=$(/usr/bin/stat -f '%g' "$file" 2>/dev/null) || return 1
        flags=$(/usr/bin/stat -f '%f' "$file" 2>/dev/null) || return 1
        device=$(/usr/bin/stat -f '%d' "$file" 2>/dev/null) || return 1
        [ "$owner" = 0 ] && [ "$group_owner" = 0 ] &&
            [ "$device" = "$root_device" ] || return 1
        case "$flags" in ''|*[!0-9]*) return 1 ;; esac
        [ "$((flags & 524288))" -eq 524288 ] || return 1
    done
}
if cache_restricted_on_system "$system_mount"; then cache_restricted=yes; fi
access_gate=no
if [ "$sip_fs" = yes ] || [ "$cache_restricted" = yes ]; then access_gate=yes; fi
printf 'RDXNU_CHECK cache_restricted=%s access_gate=%s\n' "$cache_restricted" "$access_gate"
'''.replace('__CACHE_NAMES__', names)
    anchor = "stamp=$(/bin/date -u '+%Y%m%dT%H%M%SZ' 2>/dev/null || printf unavailable)"
    if script.count(anchor) != 1:
        raise ValueError('Recovery shortcut report anchor changed unexpectedly')
    script = script.replace(anchor, cache_check + anchor, 1)
    old_report = r'''printf 'captured_utc=%s\npairing=%s\nsip_fs_bit_0x2=%s\nstaged_inspect=%s\narch_candidate_installed_by_go=no\n' \
        "$stamp" "$paired" "$sip_fs" "$inspector"'''
    new_report = r'''printf 'captured_utc=%s\npairing=%s\nsip_fs_bit_0x2=%s\nstaged_inspect=%s\ncache_restricted=%s\naccess_gate=%s\narch_candidate_installed_by_go=no\n' \
        "$stamp" "$paired" "$sip_fs" "$inspector" "$cache_restricted" "$access_gate"'''
    if script.count(old_report) != 1:
        raise ValueError('Recovery shortcut report template changed unexpectedly')
    script = script.replace(old_report, new_report, 1)
    old_gate = '[ "$paired" = yes ] && [ "$sip_fs" = yes ] && [ "$inspector" = pass ] || exit 3'
    if script.count(old_gate) != 1:
        raise ValueError('Recovery shortcut success gate changed unexpectedly')
    script = script.replace(old_gate,
                            '[ "$paired" = yes ] && [ "$access_gate" = yes ] && '
                            '[ "$inspector" = pass ] || exit 3', 1)
    script = script.replace(
        'RDXNU_STOP: Do not boot RDXNU-Test on this check alone. Return to Macintosh HD.',
        'RDXNU_STOP: Do not boot RDXNU-Test until the verified configure step succeeds.',
        1)
    return script.encode('ascii')


def shortcut_state(data, expected):
    path = data / SHORTCUT_NAME
    if not path.exists() and not path.is_symlink():
        return 'absent'
    if path.is_symlink() or not path.is_file():
        return 'conflict'
    info = path.stat()
    if (info.st_uid not in {0, data.stat().st_uid} or
            stat.S_IMODE(info.st_mode) != SHORTCUT_MODE or
            info.st_size != len(expected) or
            path.read_bytes() != expected):
        return 'conflict'
    return 'verified'


def publish_shortcut(data, expected):
    """Publish one Data-owned helper; never replace an existing file."""
    state = shortcut_state(data, expected)
    if state == 'verified':
        return 'verified'
    if state != 'absent':
        raise ValueError('an unexpected Recovery shortcut already exists')
    temporary = SHORTCUT_TEMP_PREFIX + uuid.uuid4().hex
    parent_fd = os.open(data, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    descriptor = None
    try:
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                             0o600, dir_fd=parent_fd)
        view = memoryview(expected)
        while view:
            written = os.write(descriptor, view)
            if written <= 0:
                raise OSError('short write while staging Recovery shortcut')
            view = view[written:]
        if os.geteuid() == 0:
            os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, SHORTCUT_MODE)
        os.fsync(descriptor)
        os.close(descriptor)
        descriptor = None
        os.link(temporary, SHORTCUT_NAME, src_dir_fd=parent_fd, dst_dir_fd=parent_fd,
                follow_symlinks=False)
        os.unlink(temporary, dir_fd=parent_fd)
        os.fsync(parent_fd)
    finally:
        if descriptor is not None:
            os.close(descriptor)
        try:
            os.unlink(temporary, dir_fd=parent_fd)
        except FileNotFoundError:
            pass
        os.close(parent_fd)
    if shortcut_state(data, expected) != 'verified':
        raise ValueError('published Recovery shortcut failed verification')
    return 'published'


def replace_verified_shortcut(data, previous, expected):
    """Atomically migrate only the exact first shortcut; refuse any other file."""
    if shortcut_state(data, expected) == 'verified':
        return 'verified'
    if shortcut_state(data, previous) != 'verified':
        raise ValueError('Recovery shortcut is not the verified previous version')
    temporary = SHORTCUT_TEMP_PREFIX + uuid.uuid4().hex
    parent_fd = os.open(data, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    old_fd = None
    descriptor = None
    try:
        old_fd = os.open(SHORTCUT_NAME, os.O_RDONLY | os.O_NOFOLLOW, dir_fd=parent_fd)
        old_info = os.fstat(old_fd)
        contents = bytearray()
        while len(contents) <= len(previous):
            block = os.read(old_fd, len(previous) + 1 - len(contents))
            if not block:
                break
            contents.extend(block)
        if (bytes(contents) != previous or not stat.S_ISREG(old_info.st_mode) or
                stat.S_IMODE(old_info.st_mode) != SHORTCUT_MODE or
                old_info.st_uid not in {0, data.stat().st_uid}):
            raise ValueError('Recovery shortcut changed before migration')
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                             0o600, dir_fd=parent_fd)
        view = memoryview(expected)
        while view:
            written = os.write(descriptor, view)
            if written <= 0:
                raise OSError('short write while refreshing Recovery shortcut')
            view = view[written:]
        if os.geteuid() == 0:
            os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, SHORTCUT_MODE)
        os.fsync(descriptor)
        os.close(descriptor)
        descriptor = None
        live = os.stat(SHORTCUT_NAME, dir_fd=parent_fd, follow_symlinks=False)
        if (live.st_dev, live.st_ino, live.st_size) != (
                old_info.st_dev, old_info.st_ino, old_info.st_size):
            raise ValueError('Recovery shortcut changed during migration')
        os.replace(temporary, SHORTCUT_NAME, src_dir_fd=parent_fd,
                   dst_dir_fd=parent_fd)
        os.fsync(parent_fd)
    finally:
        if descriptor is not None:
            os.close(descriptor)
        if old_fd is not None:
            os.close(old_fd)
        try:
            os.unlink(temporary, dir_fd=parent_fd)
        except FileNotFoundError:
            pass
        os.close(parent_fd)
    if shortcut_state(data, expected) != 'verified':
        raise ValueError('refreshed Recovery shortcut failed verification')
    return 'refreshed'


def shortcut_command(data):
    """Keep the typed Recovery path short, but reject an ambiguous host name."""
    mounts = sorted(VOLUMES.glob('RDXNU*Data'))
    if mounts != [data]:
        raise ValueError('short Recovery path is not unique for the mounted test Data volume')
    others = [path for path in VOLUMES.glob('RDXNU*Data/go')
              if path != data / SHORTCUT_NAME]
    if others:
        raise ValueError('another Recovery shortcut matches the short path')
    return 'sh /Volumes/RDXNU*Data/go'


def stage_shortcut(candidate, *, refresh=False):
    """Publish or explicitly refresh the check for an existing frozen payload."""
    bundle = Path(candidate).absolute()
    gate = boot.inspect(bundle)
    if gate['ready_for_controlled_physical_attempt'] is not True:
        raise ValueError('kernel, runtime, or Arch root gate is not verified')
    current = volume.container()
    data_info = volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if (data_info.get('WritableVolume') is not True or
            data_info.get('APFSContainerReference') != current['ContainerReference'] or
            boot.DATA.is_symlink() or not boot.DATA.is_dir() or
            os.geteuid() not in {0, boot.DATA.stat().st_uid}):
        raise ValueError('shortcut publication requires the exact writable test Data owner')
    command = shortcut_command(boot.DATA)
    payload = boot.DATA / payload_name(gate['candidate_kernel_uuid'])
    receipt, receipt_sha256 = verify_frozen_payload(payload, bundle, gate)
    expected = shortcut_bytes(payload.name, receipt_sha256,
                              receipt['files']['physical_recovery.sh']['sha256'],
                              receipt['files']['sha256']['sha256'])
    previous = shortcut_bytes(payload.name, receipt_sha256,
                              receipt['files']['physical_recovery.sh']['sha256'],
                              receipt['files']['sha256']['sha256'], version=2)
    first = shortcut_bytes(payload.name, receipt_sha256,
                           receipt['files']['physical_recovery.sh']['sha256'],
                           receipt['files']['sha256']['sha256'], version=1)
    state = shortcut_state(boot.DATA, expected)
    if state == 'conflict':
        if not refresh:
            raise ValueError('Recovery shortcut requires explicit --refresh-check')
        if shortcut_state(boot.DATA, previous) == 'verified':
            replace_verified_shortcut(boot.DATA, previous, expected)
        else:
            replace_verified_shortcut(boot.DATA, first, expected)
    if state == 'absent':
        publish_shortcut(boot.DATA, expected)
    volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if shortcut_state(boot.DATA, expected) != 'verified':
        raise ValueError('Recovery shortcut did not verify after publication')
    return {
        'schema': 1, 'state': 'verified', 'shortcut': str(boot.DATA / SHORTCUT_NAME),
        'typed_command': command, 'payload_directory': str(payload),
        'payload_receipt_sha256': receipt_sha256,
        'kernel_uuid': receipt['kernel_uuid'], 'policy_changed': False,
        'boot_configured': False,
    }


def command_text(path):
    helper = shlex.quote(str(path / 'physical_recovery.sh'))
    return {
        'inspect': f'/bin/sh {helper} inspect',
        'display_test_group_policy': f'/usr/bin/bputil -d -v {volume.TEST_GROUP}',
        'next_step': 'Stop after read-only inspection; verify pairing and the '
                     'cache access gate (SIP bit 0x2 or 13 restricted cache files) '
                     'before any configure action.',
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
        revision_name = payload_name(
            gate['candidate_kernel_uuid'], inventory['physical_recovery.sh']['sha256'])
        revision = boot.DATA / revision_name
        if str(revision) != gate['recovery_payload_plan']['revision_payload_directory']:
            raise ValueError('revision path differs from physical boot gate')
        if revision.exists() or revision.is_symlink():
            try:
                verify_payload(revision, inventory, gate)
                revision_state = 'verified'
            except (OSError, ValueError, KeyError, json.JSONDecodeError):
                revision_state = 'conflict'
        elif temp:
            revision_state = 'partial-temp-present'
        else:
            revision_state = 'absent'
        result['revision_payload_directory'] = str(revision)
        result['revision_payload_state'] = revision_state
        result['revision_operation'] = '--stage-revision explicitly verifies the frozen payload and current go'
        if state == 'absent':
            result['recovery_commands_after_stage'] = command_text(target)
        elif state == 'verified':
            result['recovery_commands'] = command_text(target)
    return result


def publish_payload(bundle, gate, name, sources, inventory):
    """Copy and exclusively publish one root-owned receipt-verified directory."""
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
                final_gate['recovery_payload_plan']['recovery_helper_sha256'] !=
                gate['recovery_payload_plan']['recovery_helper_sha256'] or
                final_gate['recovery_payload_plan']['sha256_helper_sha256'] !=
                gate['recovery_payload_plan']['sha256_helper_sha256'] or
                digest(boot.STAGE_RECEIPT) != staged_receipt['runtime_stage_receipt_sha256'] or
                digest(arch_root.HANDOFF_RECEIPT) != staged_receipt['root_handoff_receipt_sha256']):
            raise ValueError('physical boot prerequisites changed during Recovery payload copy')
        volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
        exclusive_rename(parent_fd, temporary, name)
        os.fsync(parent_fd)
    finally:
        os.close(parent_fd)
    target = boot.DATA / name
    return verify_payload(target, inventory, gate)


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
    short_command = shortcut_command(boot.DATA)
    expected_shortcut = shortcut_bytes(
        name, hashlib.sha256(sources['payload-receipt.json'][1]).hexdigest(),
        inventory['physical_recovery.sh']['sha256'], inventory['sha256']['sha256'])
    if shortcut_state(boot.DATA, expected_shortcut) == 'conflict':
        raise ValueError('Recovery shortcut already exists for another payload')
    receipt = publish_payload(bundle, gate, name, sources, inventory)
    publish_shortcut(boot.DATA, expected_shortcut)
    target = boot.DATA / name
    return {
        'schema': 1, 'state': 'staged-for-controlled-attempt',
        'payload_directory': str(target),
        'kernel_uuid': receipt['kernel_uuid'],
        'collection_sha256': receipt['collection_sha256'],
        'recovery_commands': command_text(target),
        'shortcut_command': short_command,
        'physical_boot_proven': False,
        'arch_boot_proven': False,
        'bootable': False,
    }


def stage_revision(candidate):
    """Publish a new helper revision without replacing the frozen first payload.

    A crash after directory publication but before the shortcut switch is
    recoverable by rerunning this exact command. No boot policy is touched.
    """
    if os.geteuid() != 0:
        raise PermissionError('Recovery payload revision staging requires root')
    bundle = Path(candidate).absolute()
    gate = boot.inspect(bundle)
    if gate['ready_for_controlled_physical_attempt'] is not True:
        raise ValueError('physical boot gate has not passed')
    current = volume.container()
    data_info = volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if (data_info.get('WritableVolume') is not True or
            data_info.get('APFSContainerReference') != current['ContainerReference'] or
            boot.DATA.is_symlink() or not boot.DATA.is_dir()):
        raise ValueError('test Data volume is not the expected writable volume')
    short_command = shortcut_command(boot.DATA)
    old_name = payload_name(gate['candidate_kernel_uuid'])
    old_path = boot.DATA / old_name
    old_receipt, old_receipt_sha256 = verify_frozen_payload(old_path, bundle, gate)
    sources, inventory = source_inventory(bundle, gate)
    helper_sha256 = inventory['physical_recovery.sh']['sha256']
    if helper_sha256 == old_receipt['files']['physical_recovery.sh']['sha256']:
        raise ValueError('Recovery helper has no new revision to stage')
    name = payload_name(gate['candidate_kernel_uuid'], helper_sha256)
    target = boot.DATA / name
    if str(target) != gate['recovery_payload_plan']['revision_payload_directory']:
        raise ValueError('revised Recovery payload path differs from physical boot gate')
    new_receipt_sha256 = hashlib.sha256(sources['payload-receipt.json'][1]).hexdigest()
    new_shortcut = shortcut_bytes(
        name, new_receipt_sha256, helper_sha256, inventory['sha256']['sha256'])
    new_shortcut_state = shortcut_state(boot.DATA, new_shortcut)
    prior_payloads = [(old_path, old_receipt, old_receipt_sha256)]
    for path in sorted(boot.DATA.glob(old_name + '-h*')):
        if path.name == name:
            continue
        suffix = path.name[len(old_name) + 2:]
        if (len(suffix) != 64 or
                any(character not in '0123456789abcdef' for character in suffix)):
            raise ValueError(f'ambiguous Recovery revision directory: {path.name}')
        prior_receipt, prior_sha256 = verify_frozen_payload(path, bundle, gate)
        if prior_receipt['files']['physical_recovery.sh']['sha256'] != suffix:
            raise ValueError(f'Recovery revision name disagrees with receipt: {path.name}')
        prior_payloads.append((path, prior_receipt, prior_sha256))
    previous_matches = []
    for path, previous_receipt, previous_sha256 in prior_payloads:
        versions = (1, 2, 3) if path == old_path else (2, 3)
        for version in versions:
            previous = shortcut_bytes(
                path.name, previous_sha256,
                previous_receipt['files']['physical_recovery.sh']['sha256'],
                previous_receipt['files']['sha256']['sha256'], version=version)
            if shortcut_state(boot.DATA, previous) == 'verified':
                previous_matches.append((path, previous_receipt, previous, version))
    if len(previous_matches) + (new_shortcut_state == 'verified') != 1:
        raise ValueError('Recovery shortcut is not one unambiguous verified prior or revised version')
    if previous_matches:
        previous_path, previous_receipt, old_shortcut, previous_version = previous_matches[0]
        if previous_receipt['files']['physical_recovery.sh']['sha256'] == helper_sha256:
            raise ValueError('Recovery helper has no new revision to stage')
    else:
        previous_path = None
        previous_version = None
    partial = sorted(item.name for item in boot.DATA.glob(
        TEMP_PREFIX + gate['candidate_kernel_uuid'].lower() + '-*'))
    if partial:
        raise ValueError(f'partial Recovery payload transaction exists: {partial}')
    if target.exists() or target.is_symlink():
        verify_payload(target, inventory, gate)
        state = 'verified-existing-revision'
    else:
        if new_shortcut_state == 'verified':
            raise ValueError('revised shortcut exists without its payload')
        if current['CapacityFree'] < sum(item['size'] for item in inventory.values()) + volume.MIN_FREE:
            raise ValueError('insufficient APFS container space for payload and reserve')
        publish_payload(bundle, gate, name, sources, inventory)
        state = 'published-revision'
    receipt, receipt_sha256 = verify_frozen_payload(target, bundle, gate)
    if (receipt_sha256 != new_receipt_sha256 or
            receipt['files']['physical_recovery.sh']['sha256'] != helper_sha256):
        raise ValueError('revised Recovery payload receipt does not match current source')
    if new_shortcut_state != 'verified':
        replace_verified_shortcut(boot.DATA, old_shortcut, new_shortcut)
    volume.expected_volume(boot.DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if shortcut_state(boot.DATA, new_shortcut) != 'verified':
        raise ValueError('revised Recovery shortcut did not verify')
    # The install command is a separate Data-root file. If publication fails
    # after go moves to v3, rerunning this action verifies the existing
    # revision/go and resumes this final exclusive publication step.
    install_result = install_wrapper.publish(bundle)
    return {
        'schema': 1, 'state': state,
        'legacy_payload_directory': str(old_path),
        'previous_payload_directory': str(previous_path) if previous_path else None,
        'previous_shortcut_version': previous_version,
        'payload_directory': str(target),
        'payload_receipt_sha256': receipt_sha256,
        'recovery_helper_sha256': helper_sha256,
        'kernel_uuid': receipt['kernel_uuid'],
        'collection_sha256': receipt['collection_sha256'],
        'shortcut_command': short_command,
        'install_command': install_result['install_command'],
        'install_state': install_result['state'],
        'install_publication_state': install_result['publication_state'],
        'install_sha256': install_result['install_sha256'],
        'policy_changed': False, 'boot_configured': False,
        'physical_boot_proven': False, 'arch_boot_proven': False,
        'bootable': False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', type=Path, required=True,
                        help='immutable offline T6020 physical bundle to inspect')
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument('--stage', action='store_true',
                         help='explicit root-only publish to verified RDXNU-Test Data')
    actions.add_argument('--stage-check', action='store_true',
                         help='publish the diagnostic Data-root go shortcut for a frozen payload')
    actions.add_argument('--refresh-check', action='store_true',
                         help='replace only a verified first-generation go shortcut')
    actions.add_argument('--stage-revision', action='store_true',
                         help='root-only publish a new helper revision and repoint verified go')
    args = parser.parse_args()
    try:
        result = (stage_revision(args.candidate) if args.stage_revision else
                  stage(args.candidate) if args.stage else
                  stage_shortcut(args.candidate, refresh=args.refresh_check)
                  if args.stage_check or args.refresh_check else
                  inspect(args.candidate))
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'Physical Recovery payload staging failed: {error}\n')


if __name__ == '__main__':
    main()
