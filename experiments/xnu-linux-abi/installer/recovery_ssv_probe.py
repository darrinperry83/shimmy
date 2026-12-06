#!/usr/bin/env python3
"""Prepare a guarded, current-candidate Recovery SSV policy experiment.

The default action is read-only. --publish places a short command on the
isolated test Data volume. Running that command in paired One True Recovery
requires a separate typed confirmation and owner authentication. It changes
only the exact test group's signed-system-volume policy bit; it never changes
the primary macOS policy, selects a startup disk, configures a kernel, creates
a snapshot, or reboots.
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
import uuid

sys.dont_write_bytecode = True
import physical_volume as volume
import prepare_physical_boot as boot
import recovery_install_wrapper as install


NAME = 'ssv'
MODE = 0o755
TEMP_PREFIX = '.rdxnu-ssv-'
CANDIDATE = (volume.ABI / 'out/boot-candidates/'
             '0186fe43b32e004a-boot-35e68f979e20')
KERNEL_UUID = '1316C8CD-A918-3136-BBD7-585213331127'
COLLECTION_SHA256 = (
    '0186fe43b32e004a100f0806a00d8d68b7015d6d563252620cfa138a867b1a2b')
EXPECTED_COIH = (
    '50C3100AD568E3FF43EF5372F065265D867B3D67E23BFB20FF8EED6311518D5'
    'BE86FADF8399D82773DAE69D553BB6F28')
COIH_RE = re.compile(
    r'(?im)^[ \t]*CustomKC or fuOS Image4 Hash[ \t]+\(coih\):[ \t]*'
    r'([0-9A-Fa-f]{96})[ \t]*$')
SSV_RE = re.compile(
    r'(?im)^[ \t]*Signed System Volume Status:[ \t]*'
    r'(Enabled|Disabled)[ \t]+\(sip1\):[ \t]*(absent|1|true)[ \t]*$')


def _sha256(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def policy_state(policy):
    """Parse only the two policy fields required for this exact experiment."""
    coih = COIH_RE.findall(policy)
    ssv = SSV_RE.findall(policy)
    if len(coih) != 1 or len(ssv) != 1:
        raise ValueError('test-group coih or sip1 display is ambiguous')
    mode, value = ssv[0]
    if (mode, value.lower()) == ('Enabled', 'absent'):
        setting = 'enabled'
    elif mode == 'Disabled' and value.lower() in {'1', 'true'}:
        setting = 'disabled'
    else:
        raise ValueError('test-group sip1 display is inconsistent')
    return coih[0].upper(), setting


def script_bytes(go_sha256, install_sha256, tool_sha256, payload_name):
    """Render the owner-facing script without touching a live volume."""
    for label, value in (
            ('go', go_sha256), ('install', install_sha256),
            ('SHA helper', tool_sha256)):
        if not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value):
            raise ValueError(f'invalid {label} SHA-256')
    if (not isinstance(payload_name, str) or
            not re.fullmatch(r'rdxnu-arch-attempt-'
                             r'[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}'
                             r'-h[0-9a-f]{64}', payload_name)):
        raise ValueError('unsafe pinned payload name')
    script = r'''#!/bin/sh
# Generated target-specific RDXNU SSV experiment. No boot or startup change.
set -eu
fail() { printf 'RDXNU_SSV_FAIL %s\n' "$*" >&2; exit 2; }
[ "$(/usr/bin/id -u)" = 0 ] || fail 'Run as root in paired Recovery'
[ "$(/usr/sbin/sysctl -n kern.hv_vmm_present)" = 0 ] || fail 'Physical Mac required'
[ "$(/usr/sbin/sysctl -n hw.model)" = '__MODEL__' ] || fail 'Wrong Mac model'
data=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || fail 'Data path unavailable'
case "$data" in /Volumes/*) ;; *) fail 'Run from mounted RDXNU-Test Data' ;; esac
field() { printf '%s\n' "$1" | /usr/bin/plutil -extract "$2" raw - 2>/dev/null; }
data_info=$(/usr/sbin/diskutil info -plist "$data") || fail 'Data volume unavailable'
[ "$(field "$data_info" VolumeUUID)" = '__GROUP__' ] || fail 'Wrong Data UUID'
[ "$(field "$data_info" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong Data group'
[ "$(field "$data_info" MountPoint)" = "$data" ] || fail 'Data mount changed'
[ "$(field "$data_info" FileVault)" = false ] || fail 'Data FileVault must be off'
container=$(field "$data_info" APFSContainerReference) || fail 'Data container unavailable'
system_info=$(/usr/sbin/diskutil info -plist '__SYSTEM__') || fail 'Test System unavailable'
[ "$(field "$system_info" VolumeUUID)" = '__SYSTEM__' ] || fail 'Wrong System UUID'
[ "$(field "$system_info" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong System group'
[ "$(field "$system_info" APFSContainerReference)" = "$container" ] || fail 'Test volumes are in different containers'
[ "$(field "$system_info" FileVault)" = false ] || fail 'System FileVault must be off'
[ "$(field "$system_info" Sealed)" = No ] || fail 'Test System seal state changed'
[ "$(field "$system_info" Bootable)" = true ] || fail 'Test System is no longer bootable'
system_mount=$(field "$system_info" MountPoint) || fail 'Mount test System first'
case "$system_mount" in /Volumes/*) ;; *) fail 'Test System is not mounted in /Volumes' ;; esac
mounted=$(/usr/sbin/diskutil info -plist "$system_mount") || fail 'System mount unavailable'
[ "$(field "$mounted" VolumeUUID)" = '__SYSTEM__' ] || fail 'System mount identity changed'
container_info=$(/usr/sbin/diskutil apfs list -plist "$container") || fail 'Container unavailable'
[ "$(field "$container_info" Containers.0.APFSContainerUUID)" = '__CONTAINER__' ] || fail 'Wrong APFS container'
payload=$data/__PAYLOAD__
[ -d "$payload" ] && [ ! -L "$payload" ] || fail 'Pinned payload missing'
[ "$(/usr/bin/stat -f '%u' "$payload")" = 0 ] || fail 'Pinned payload is not root-owned'
regular_root_file() {
    [ -f "$1" ] && [ ! -L "$1" ] &&
        [ "$(/usr/bin/stat -f '%u' "$1" 2>/dev/null)" = 0 ] ||
        fail "Pinned file is missing or unsafe: $1"
}
verify_pins() {
    regular_root_file "$data/go"
    regular_root_file "$data/install"
    regular_root_file "$payload/sha256"
    [ "$("$payload/sha256" "$payload/sha256")" = '__TOOL_SHA__' ] || fail 'SHA helper changed'
    [ "$("$payload/sha256" "$data/go")" = '__GO_SHA__' ] || fail 'go changed'
    [ "$("$payload/sha256" "$data/install")" = '__INSTALL_SHA__' ] || fail 'install changed'
}
policy_ok() {
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'one true recoveryOS' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'OS Pairing Status[[:space:]]*:[[:space:]]*Paired([[:space:]]|$)' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*Security Mode:[[:space:]]*Permissive([[:space:]]+Security)?([[:space:]]*\(smb0[[:space:]]*&&[[:space:]]*smb1\):[[:space:]]*1)?[[:space:]]*$' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*CustomKC or fuOS Image4 Hash[[:space:]]+\(coih\):[[:space:]]*__COIH__[[:space:]]*$'
}
ssv_enabled() {
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*Signed System Volume Status:[[:space:]]*Enabled[[:space:]]+\(sip1\):[[:space:]]*absent[[:space:]]*$'
}
ssv_disabled() {
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*Signed System Volume Status:[[:space:]]*Disabled[[:space:]]+\(sip1\):[[:space:]]*(1|true)[[:space:]]*$'
}
verify_pins
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not read exact test-group policy'
policy_ok "$policy" || fail 'Recovery pairing, Permissive mode, or installed kernel changed'
if ssv_disabled "$policy"; then
    printf '%s\n' 'RDXNU_SSV sip1=disabled coih=verified changed=0'
    exit 0
fi
ssv_enabled "$policy" || fail 'Current sip1 state is not the expected enabled state'
printf '%s\n' 'This changes SSV verification only for RDXNU-Test.' \
    'It tests whether XNU rejected the unsealed test root.' \
    'It does not configure or reboot the Mac. Type SSV to continue.'
printf '%s' 'Confirmation: ' >&2
IFS= read -r answer </dev/tty || fail 'No interactive confirmation'
[ "$answer" = SSV ] || fail 'Confirmation did not match'
verify_pins
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not re-read policy'
policy_ok "$policy" && ssv_enabled "$policy" || fail 'Policy changed before SSV operation'
/usr/bin/bputil -s -v '__GROUP__' || fail 'Targeted SSV policy change failed'
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not verify changed policy'
policy_ok "$policy" || fail 'Pairing, Permissive mode, or custom kernel changed after policy operation'
ssv_disabled "$policy" || fail 'SSV verification remains enabled after policy operation'
verify_pins
printf '%s\n' 'RDXNU_SSV sip1=disabled coih=verified changed=1' \
    'RDXNU_SSV physical_boot_proven=0 arch_boot_proven=0'
'''
    replacements = {
        '__MODEL__': volume.MODEL,
        '__GROUP__': volume.TEST_GROUP,
        '__SYSTEM__': volume.TEST_SYSTEM,
        '__CONTAINER__': volume.CONTAINER_UUID,
        '__PAYLOAD__': payload_name,
        '__COIH__': EXPECTED_COIH,
        '__TOOL_SHA__': tool_sha256,
        '__GO_SHA__': go_sha256,
        '__INSTALL_SHA__': install_sha256,
    }
    for marker, value in replacements.items():
        if marker not in script:
            raise ValueError(f'SSV template marker changed: {marker}')
        script = script.replace(marker, value)
    return script.encode('ascii')


def state(data, expected):
    path = data / NAME
    try:
        info = path.lstat()
    except FileNotFoundError:
        return 'absent'
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or
            stat.S_IMODE(info.st_mode) != MODE or info.st_size != len(expected) or
            path.read_bytes() != expected):
        return 'conflict'
    return 'verified'


def inspect(candidate=CANDIDATE):
    """Read-only publication plan from the fully verified current candidate."""
    bundle = Path(candidate).resolve(strict=True)
    if bundle != CANDIDATE.resolve(strict=True):
        raise ValueError('this SSV probe is pinned to the current candidate')
    current = boot.inspect(bundle)
    if (current['ready_for_controlled_physical_attempt'] is not True or
            current['candidate_kernel_uuid'] != KERNEL_UUID or
            current['candidate_collection_sha256'] != COLLECTION_SHA256):
        raise ValueError('pinned physical candidate is not ready')
    plan, _ = install.inspect(bundle)
    if plan['state'] != 'verified':
        raise ValueError('current Recovery install script is not verified')
    data = boot.DATA
    data_info = volume.expected_volume(data, volume.TEST_GROUP, volume.TEST_GROUP)
    system_info = volume.expected_volume(
        Path('/Volumes/RDXNU-Test'), volume.TEST_SYSTEM, volume.TEST_GROUP)
    if (data_info.get('FileVault') is not False or
            system_info.get('FileVault') is not False or
            system_info.get('Sealed') != 'No' or
            system_info.get('Bootable') is not True):
        raise ValueError('test volume encryption, seal, or bootable state changed')
    payload = Path(plan['payload_directory'])
    receipt = json.loads((payload / 'payload-receipt.json').read_text())
    tool_sha256 = receipt['files']['sha256']['sha256']
    if _sha256(payload / 'sha256') != tool_sha256:
        raise ValueError('staged SHA helper changed')
    policy = subprocess.check_output(
        ['/usr/bin/bputil', '-d', '-v', volume.TEST_GROUP], text=True)
    coih, sip1 = policy_state(policy)
    if coih != EXPECTED_COIH:
        raise ValueError('test group does not select the current custom kernel')
    expected = script_bytes(
        plan['go_sha256'], plan['install_sha256'], tool_sha256, payload.name)
    return {
        'schema': 1,
        'state': state(data, expected),
        'action': 'prepare candidate-pinned SSV experiment',
        'candidate': str(bundle),
        'test_group_uuid': volume.TEST_GROUP,
        'current_coih': coih,
        'current_sip1': sip1,
        'ssv_command': 'sh /Volumes/RDXNU*Data/ssv',
        'script_sha256': hashlib.sha256(expected).hexdigest(),
        'policy_changed': False,
        'boot_configured': False,
        'startup_changed': False,
        'physical_boot_proven': False,
    }, expected


def publish(candidate=CANDIDATE):
    """Root-only exclusive Data-root publication; no policy change."""
    if os.geteuid() != 0:
        raise PermissionError('SSV probe publication requires root')
    plan, expected = inspect(candidate)
    data = boot.DATA
    if plan['state'] == 'verified':
        return dict(plan, publication_state='verified')
    if plan['state'] != 'absent':
        raise ValueError('unexpected Data-root ssv file already exists')
    parent_fd = os.open(data, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    temporary = TEMP_PREFIX + uuid.uuid4().hex
    descriptor = None
    created = None
    verified = False
    try:
        descriptor = os.open(
            temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
            0o600, dir_fd=parent_fd)
        view = memoryview(expected)
        while view:
            written = os.write(descriptor, view)
            if written <= 0:
                raise OSError('short write while publishing SSV command')
            view = view[written:]
        os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, MODE)
        os.fsync(descriptor)
        info = os.fstat(descriptor)
        created = (info.st_dev, info.st_ino)
        os.close(descriptor)
        descriptor = None
        os.link(temporary, NAME, src_dir_fd=parent_fd,
                dst_dir_fd=parent_fd, follow_symlinks=False)
        os.fsync(parent_fd)
        verified_plan, current = inspect(candidate)
        if verified_plan['state'] != 'verified' or current != expected:
            raise ValueError('published SSV command or prerequisites changed')
        verified = True
        return dict(verified_plan, publication_state='published')
    finally:
        if descriptor is not None:
            os.close(descriptor)
        if not verified and created is not None:
            try:
                live = os.stat(NAME, dir_fd=parent_fd, follow_symlinks=False)
                if (live.st_dev, live.st_ino) == created:
                    os.unlink(NAME, dir_fd=parent_fd)
                    os.fsync(parent_fd)
            except FileNotFoundError:
                pass
        try:
            os.unlink(temporary, dir_fd=parent_fd)
        except FileNotFoundError:
            pass
        os.close(parent_fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', type=Path, default=CANDIDATE)
    parser.add_argument('--publish', action='store_true',
                        help='root-only exclusive publication to test Data')
    args = parser.parse_args()
    try:
        plan = publish(args.candidate) if args.publish else inspect(args.candidate)[0]
        print(json.dumps(plan, indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'RDXNU SSV probe preparation failed: {error}\n')


if __name__ == '__main__':
    main()
