#!/usr/bin/env python3
"""Render a short, pinned Recovery command for the configured Arch attempt.

The generated shell script lives at the root of the exact test Data volume. It
reruns the version-3 ``go`` diagnostic, asks for an interactive confirmation,
then invokes only the pinned Recovery helper's restore and configure actions.
Rendering does not publish the script or change the live boot policy.
"""

import hashlib
import os
from pathlib import Path
import re
import stat
import uuid

import physical_volume as volume
import prepare_physical_boot as boot


INSTALL_NAME = 'install'
INSTALL_MODE = 0o755
CONFIRMATION = 'ARCH'
TEMP_PREFIX = '.rdxnu-install-'


def _digest(value, description):
    if not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value):
        raise ValueError(f'invalid {description} SHA-256')
    return value


def _payload_name(value, helper_sha256):
    prefix = 'rdxnu-arch-attempt-'
    if not isinstance(value, str) or not value.startswith(prefix):
        raise ValueError('unsafe Recovery payload name')
    name = value[len(prefix):]
    pieces = name.split('-h', 1)
    if len(pieces) != 2 or pieces[1] != helper_sha256:
        raise ValueError('Recovery payload name does not pin this helper')
    try:
        identifier = str(uuid.UUID(pieces[0]))
    except ValueError as error:
        raise ValueError('unsafe Recovery payload UUID') from error
    if pieces[0] != identifier or value != prefix + identifier + '-h' + helper_sha256:
        raise ValueError('noncanonical Recovery payload name')
    return value


def wrapper_bytes(payload_name, receipt_sha256, helper_sha256,
                  tool_sha256, go_sha256):
    """Return ASCII shell bytes bound to the exact v3 diagnostic and payload.

    Callers must separately verify and publish these bytes on the test Data
    volume. A changed ``go`` or payload causes the generated script to fail
    before it offers confirmation or calls ``kmutil`` through the helper.
    """
    receipt = _digest(receipt_sha256, 'payload receipt')
    helper = _digest(helper_sha256, 'Recovery helper')
    tool = _digest(tool_sha256, 'SHA-256 tool')
    go = _digest(go_sha256, 'Recovery go diagnostic')
    payload = _payload_name(payload_name, helper)
    script = r'''#!/bin/sh
# Generated RDXNU Recovery installer for one pinned Arch attempt.
set -eu
fail() { printf 'RDXNU_INSTALL_FAIL %s\n' "$*" >&2; exit 2; }
[ "$(/usr/bin/id -u)" = 0 ] || fail 'Run as root in paired Recovery'
data=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || fail 'Data path is unavailable'
case "$data" in /Volumes/*) ;; *) fail 'Run from mounted RDXNU-Test Data' ;; esac
field() { printf '%s\n' "$1" | /usr/bin/plutil -extract "$2" raw - 2>/dev/null; }
info=$(/usr/sbin/diskutil info -plist "$data") || fail 'Data volume is unavailable'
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
[ -d "$payload" ] && [ ! -L "$payload" ] || fail 'Pinned payload is missing or unsafe'
[ "$(/usr/bin/stat -f '%u' "$payload")" = 0 ] || fail 'Pinned payload is not root-owned'
regular_root_file() {
    [ -f "$1" ] && [ ! -L "$1" ] &&
        [ "$(/usr/bin/stat -f '%u' "$1" 2>/dev/null)" = 0 ] ||
        fail "Pinned file is missing or unsafe: $1"
}
verify_pins() {
    regular_root_file "$data/go"
    regular_root_file "$payload/sha256"
    regular_root_file "$payload/payload-receipt.json"
    regular_root_file "$payload/physical_recovery.sh"
    [ "$("$payload/sha256" "$payload/sha256")" = '__TOOL_SHA__' ] || fail 'SHA-256 tool changed'
    [ "$("$payload/sha256" "$data/go")" = '__GO_SHA__' ] || fail 'go diagnostic changed'
    [ "$("$payload/sha256" "$payload/payload-receipt.json")" = '__RECEIPT_SHA__' ] || fail 'Payload receipt changed'
    [ "$("$payload/sha256" "$payload/physical_recovery.sh")" = '__HELPER_SHA__' ] || fail 'Recovery helper changed'
}
verify_pins
printf '%s\n' 'Checking paired Recovery, cache access, and the staged kernel...'
if check_output=$(/bin/sh "$data/go" 2>&1); then
    printf '%s\n' "$check_output"
else
    printf '%s\n' "${check_output-}"
    fail 'go diagnostic did not pass; boot configuration was not started'
fi
printf '%s\n' "$check_output" | /usr/bin/grep -Eq '^RDXNU_CHECK pairing=yes sip_fs_bit_0x2=(yes|no)$' ||
    fail 'go did not confirm pairing'
printf '%s\n' "$check_output" | /usr/bin/grep -Eq '^RDXNU_CHECK cache_restricted=(yes|no) access_gate=yes$' ||
    fail 'go did not confirm cache access'
if ! printf '%s\n' "$check_output" | /usr/bin/grep -Fxq 'RDXNU_CHECK pairing=yes sip_fs_bit_0x2=yes'; then
    printf '%s\n' "$check_output" | /usr/bin/grep -Fxq 'RDXNU_CHECK cache_restricted=yes access_gate=yes' ||
        fail 'cache access report is inconsistent with the SIP result'
fi
printf '%s\n' "$check_output" | /usr/bin/grep -Fxq 'RDXNU_CHECK staged_inspect=pass configure_not_run=1' ||
    fail 'go did not inspect the staged payload'
verify_pins
printf '%s\n' 'The checks passed. Type ARCH to install the pinned custom boot object.'
printf '%s' 'Confirmation: ' >&2
IFS= read -r answer </dev/tty || fail 'No interactive confirmation was received'
[ "$answer" = 'ARCH' ] || fail 'Confirmation did not match; boot configuration was not started'
verify_pins
/bin/sh "$payload/physical_recovery.sh" prepare-restore || fail 'Restore ticket preparation failed'
verify_pins
/bin/sh "$payload/physical_recovery.sh" configure || fail 'Kernel boot configuration failed'
printf '%s\n' 'RDXNU_INSTALL configured=1 physical_boot_proven=0 arch_boot_proven=0'
'''
    replacements = {
        '__GROUP__': volume.TEST_GROUP,
        '__SYSTEM__': volume.TEST_SYSTEM,
        '__CONTAINER__': volume.CONTAINER_UUID,
        '__PAYLOAD__': payload,
        '__TOOL_SHA__': tool,
        '__GO_SHA__': go,
        '__RECEIPT_SHA__': receipt,
        '__HELPER_SHA__': helper,
    }
    for marker, value in replacements.items():
        if script.count(marker) < 1:
            raise ValueError(f'Recovery installer template marker changed: {marker}')
        script = script.replace(marker, value)
    return script.encode('ascii')


def install_state(data, expected):
    """Classify the Data-root script without following an existing symlink."""
    path = data / INSTALL_NAME
    try:
        info = path.lstat()
    except FileNotFoundError:
        return 'absent'
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or
            stat.S_IMODE(info.st_mode) != INSTALL_MODE or
            info.st_size != len(expected) or path.read_bytes() != expected):
        return 'conflict'
    return 'verified'


def inspect(candidate):
    """Read-only plan for exactly the staged v3 diagnostic and payload."""
    # Import lazily so the payload stager can import this module when adding a
    # combined installer action without creating an import cycle.
    import stage_physical_recovery_payload as recovery

    bundle = Path(candidate).absolute()
    gate = boot.inspect(bundle)
    if gate['ready_for_controlled_physical_attempt'] is not True:
        raise ValueError('physical boot gate has not passed')
    container = volume.container()
    data = boot.DATA
    info = volume.expected_volume(data, volume.TEST_GROUP, volume.TEST_GROUP)
    if (data.is_symlink() or not data.is_dir() or
            info.get('WritableVolume') is not True or
            info.get('APFSContainerReference') != container['ContainerReference']):
        raise ValueError('test Data mount is not the expected writable volume')
    name = recovery.payload_name(gate['candidate_kernel_uuid'],
                                 gate['recovery_payload_plan']['recovery_helper_sha256'])
    payload = data / name
    receipt, receipt_sha256 = recovery.verify_frozen_payload(payload, bundle, gate)
    helper_sha256 = receipt['files']['physical_recovery.sh']['sha256']
    tool_sha256 = receipt['files']['sha256']['sha256']
    if helper_sha256 != gate['recovery_payload_plan']['recovery_helper_sha256']:
        raise ValueError('staged helper differs from the current candidate')
    go_bytes = recovery.shortcut_bytes(name, receipt_sha256, helper_sha256,
                                       tool_sha256, version=3)
    if (recovery.shortcut_state(data, go_bytes) != 'verified' or
            (data / recovery.SHORTCUT_NAME).stat().st_uid != 0):
        raise ValueError('Data-root go is not the exact root-owned v3 diagnostic')
    expected = wrapper_bytes(name, receipt_sha256, helper_sha256, tool_sha256,
                             hashlib.sha256(go_bytes).hexdigest())
    command = recovery.shortcut_command(data).removesuffix('/go') + '/install'
    return {
        'schema': 1,
        'state': install_state(data, expected),
        'candidate': str(bundle),
        'data_volume': str(data),
        'target_group_uuid': volume.TEST_GROUP,
        'test_system_uuid': volume.TEST_SYSTEM,
        'payload_directory': str(payload),
        'go_sha256': hashlib.sha256(go_bytes).hexdigest(),
        'install_sha256': hashlib.sha256(expected).hexdigest(),
        'install_command': command,
        'policy_changed': False,
        'boot_configured': False,
        'physical_boot_proven': False,
        'arch_boot_proven': False,
    }, expected


def _publish_bytes(data, expected):
    """Exclusively publish one root-owned install file, rolling back bad output."""
    if install_state(data, expected) == 'verified':
        return 'verified', None
    if install_state(data, expected) != 'absent':
        raise ValueError('unexpected install command already exists')
    temporary = TEMP_PREFIX + uuid.uuid4().hex
    parent_fd = os.open(data, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    descriptor = None
    created = None
    verified = False
    try:
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL |
                             os.O_NOFOLLOW, 0o600, dir_fd=parent_fd)
        view = memoryview(expected)
        while view:
            written = os.write(descriptor, view)
            if written <= 0:
                raise OSError('short write while staging install command')
            view = view[written:]
        os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, INSTALL_MODE)
        os.fsync(descriptor)
        info = os.fstat(descriptor)
        created = (info.st_dev, info.st_ino)
        os.close(descriptor)
        descriptor = None
        os.link(temporary, INSTALL_NAME, src_dir_fd=parent_fd,
                dst_dir_fd=parent_fd, follow_symlinks=False)
        os.fsync(parent_fd)
        if install_state(data, expected) != 'verified':
            raise ValueError('published install command failed verification')
        verified = True
        return 'published', created
    finally:
        if descriptor is not None:
            os.close(descriptor)
        if not verified and created is not None:
            try:
                live = os.stat(INSTALL_NAME, dir_fd=parent_fd,
                               follow_symlinks=False)
                if (live.st_dev, live.st_ino) == created:
                    os.unlink(INSTALL_NAME, dir_fd=parent_fd)
                    os.fsync(parent_fd)
            except FileNotFoundError:
                pass
        try:
            os.unlink(temporary, dir_fd=parent_fd)
        except FileNotFoundError:
            pass
        os.close(parent_fd)


def _rollback_published(data, expected, created):
    """Remove only our still-verified inode after a later staging check fails."""
    if created is None or install_state(data, expected) != 'verified':
        return
    parent_fd = os.open(data, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        try:
            live = os.stat(INSTALL_NAME, dir_fd=parent_fd,
                           follow_symlinks=False)
        except FileNotFoundError:
            return
        if (live.st_dev, live.st_ino) == created:
            os.unlink(INSTALL_NAME, dir_fd=parent_fd)
            os.fsync(parent_fd)
    finally:
        os.close(parent_fd)


def publish(candidate):
    """Root-only guarded Data publication; never configures boot or policy."""
    if os.geteuid() != 0:
        raise PermissionError('install command publication requires root')
    plan, expected = inspect(candidate)
    if plan['state'] == 'conflict':
        raise ValueError('unexpected install command already exists')
    state, created = _publish_bytes(boot.DATA, expected)
    try:
        verified, current = inspect(candidate)
        if verified['state'] != 'verified' or current != expected:
            raise ValueError('published install command or staged inputs changed')
    except Exception:
        if state == 'published':
            _rollback_published(boot.DATA, expected, created)
        raise
    return dict(verified, publication_state=state)
