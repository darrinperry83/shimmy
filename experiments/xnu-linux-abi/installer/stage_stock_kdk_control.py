#!/usr/bin/env python3
"""Inspect or stage the exact stock 25F80 Mac14,5 XNU boot control.

The default action is read-only. --stage copies a verified stock fileset KC,
a pinned hash helper, and a guarded short Recovery command to the exact test
Data volume. This host tool never changes LocalPolicy or startup selection.
The KC was extracted from the current matching macOS Preboot and is the
strongest available physical XNU control. The existing guarded ``install``
can restore the still-unproven Arch candidate afterward.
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
import stage_console_root_diagnostic as secure

sys.path.insert(0, str(volume.ABI))
import stock_collection


DATA = boot.DATA
COMMAND = 'stock'
M1N1_COIH = ('44D07B8FE2E253FD390135DF9B2B06D1F5DF7BAFEBDBD911678630C91B2FC465'
             'C6155FD84DBD091475F87126F6AFF16E')
KERNEL_UUID = '24CFFB64-4032-38AF-AD6A-48C74B5137BD'
COLLECTION_SHA256 = 'ae3f7e0a11ec1f0f4b70b5a4bb893634783d5ed05bf1ff43e0be64ae7599a244'
STOCK_DIR = (volume.ABI / 'out/host-builds/25F80/Mac14,5-j414cap-t6020/'
             'driver-check')
STOCK_KC = STOCK_DIR / 'stock-boot.kc'
STOCK_RECEIPT = STOCK_DIR / 'stock-collection.json'
STOCK_RECEIPT_SHA256 = '887b7aedcf7200ece3df5aa09ffcfad68ccaa19e85729276a673fc41705258cc'
SHA_TOOL_SHA256 = '3c5f16750cd469a8b2356a6a8f2781f6a2f1dfca491dd58c41137472a0c8c06f'
PAYLOAD = 'rdxnu-stock-xnu-control-' + COLLECTION_SHA256[:16]
FILES = {'control.kc': 0o644, 'sha256': 0o755, 'payload-receipt.json': 0o644}
BLOCK = 8 * 1024 * 1024


def digest(path):
    sha = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(BLOCK), b''):
            sha.update(block)
    return sha.hexdigest()


def sources_and_receipt():
    if not stat.S_ISREG(STOCK_RECEIPT.lstat().st_mode):
        raise ValueError('stock KC inventory is not a real file')
    if digest(STOCK_RECEIPT) != STOCK_RECEIPT_SHA256:
        raise ValueError('stock KC inventory changed')
    stock = json.loads(STOCK_RECEIPT.read_text())
    if (stock.get('product_build') != volume.BUILD or
            stock.get('board') != 'j414cap' or
            stock.get('extracted') != str(STOCK_KC) or
            stock.get('extracted_sha256') != COLLECTION_SHA256 or
            stock.get('loaded_ids_absent_from_boot_collection') != [] or
            stock.get('loaded_uuid_mismatches') != [] or
            stock.get('custom_collection_linked') is not False or
            stock.get('signature_verification_performed') is not False):
        raise ValueError('stock KC inventory differs from recorded 25F80 control')
    sources = {'control.kc': STOCK_KC, 'sha256': boot.SHA_HELPER}
    for path in sources.values():
        if not stat.S_ISREG(path.lstat().st_mode):
            raise ValueError(f'pinned control source is not a real file: {path}')
    if digest(sources['control.kc']) != COLLECTION_SHA256:
        raise ValueError('stock XNU collection changed')
    entries = stock_collection.fileset_entries(STOCK_KC.read_bytes())
    if (entries != stock.get('entries') or len(entries) != 357 or
            [item['uuid'] for item in entries if item['identifier'] == 'com.apple.kernel'] !=
            [KERNEL_UUID]):
        raise ValueError('stock fileset identities differ from inventory')
    inspected = subprocess.run(['kmutil', 'inspect', '--boot-path', str(STOCK_KC),
                                '--no-variant-extension', '--no-header'],
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if inspected.returncode:
        raise ValueError('kmutil inspect rejected exact stock KC')
    if digest(sources['sha256']) != SHA_TOOL_SHA256:
        raise ValueError('Recovery SHA-256 helper changed')
    files = {name: {'size': path.stat().st_size, 'sha256': digest(path),
                    'mode': oct(FILES[name])} for name, path in sources.items()}
    receipt = {
        'schema': 1,
        'state': 'staged-stock-25f80-xnu-control-only',
        'stock_receipt_sha256': STOCK_RECEIPT_SHA256,
        'stock_source_image4_sha256': stock['source_sha256'],
        'model': volume.MODEL,
        'board': 'j414cap',
        'machine': 'T6020',
        'build': volume.BUILD,
        'kernel_uuid': KERNEL_UUID,
        'collection_sha256': COLLECTION_SHA256,
        'collection_size': sources['control.kc'].stat().st_size,
        'm1n1_coih_before_control': M1N1_COIH,
        'stock_kernel_and_driver_set': True,
        'source_kind': 'stock-25F80-preboot-extraction',
        'system_uuid': volume.TEST_SYSTEM,
        'group_uuid': volume.TEST_GROUP,
        'container_uuid': volume.CONTAINER_UUID,
        'files': files,
        'boot_configured': False,
        'physical_boot_proven': False,
        'arch_boot_proven': False,
    }
    receipt_bytes = (json.dumps(receipt, indent=2, sort_keys=True) + '\n').encode('ascii')
    return sources, files, receipt_bytes


def command_bytes(files, receipt_sha256):
    pins = {name: item['sha256'] for name, item in files.items()}
    pins['receipt'] = receipt_sha256
    if (set(files) != {'control.kc', 'sha256'} or
            pins['control.kc'] != COLLECTION_SHA256 or
            pins['sha256'] != SHA_TOOL_SHA256 or
            any(not re.fullmatch(r'[0-9a-f]{64}', item) for item in pins.values())):
        raise ValueError('invalid stock payload pins')
    script = r'''#!/bin/sh
# Generated for one exact RDXNU-Test Mac. This replaces the proven m1n1 boot
# object with an exact extracted stock 25F80 XNU KC; it does not boot Arch.
set -eu
fail() { printf 'RDXNU_STOCK_FAIL %s\n' "$*" >&2; exit 2; }
[ "$(/usr/bin/id -u)" = 0 ] || fail 'Run as root in paired Recovery'
[ "$(/usr/sbin/sysctl -n kern.hv_vmm_present)" = 0 ] || fail 'Physical Mac required'
[ "$(/usr/sbin/sysctl -n hw.model)" = '__MODEL__' ] || fail 'Wrong Mac model'
target_type=$(/usr/sbin/sysctl -n hw.targettype 2>/dev/null | /usr/bin/tr '[:upper:]' '[:lower:]' || :)
case "$target_type" in ''|j414cap|j414c) ;; *) fail 'Wrong Mac board' ;; esac
data=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || fail 'Data path unavailable'
[ "$data" = '/Volumes/RDXNU-Test - Data' ] && [ ! -L "$data" ] || fail 'Wrong Data mount path'
[ "$(/usr/bin/stat -f '%u:%g:%Lp' "$data")" = '0:0:755' ] || fail 'Data root is not protected'
field() { printf '%s\n' "$1" | /usr/bin/plutil -extract "$2" raw - 2>/dev/null; }
valid_device() { printf '%s\n' "$1" | /usr/bin/grep -Eq '^disk[0-9]+s[0-9]+$'; }
data_info=$(/usr/sbin/diskutil info -plist "$data") || fail 'Data volume unavailable'
[ "$(field "$data_info" VolumeUUID)" = '__GROUP__' ] || fail 'Wrong Data UUID'
[ "$(field "$data_info" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong Data group'
[ "$(field "$data_info" MountPoint)" = "$data" ] || fail 'Data mount changed'
[ "$(field "$data_info" FileVault)" = false ] || fail 'Data FileVault must be off'
container=$(field "$data_info" APFSContainerReference) || fail 'Data container unavailable'
container_info=$(/usr/sbin/diskutil apfs list -plist "$container") || fail 'Container unavailable'
[ "$(field "$container_info" Containers.0.APFSContainerUUID)" = '__CONTAINER__' ] || fail 'Wrong APFS container'
system_info=$(/usr/sbin/diskutil info -plist '__SYSTEM__') || fail 'Test System unavailable'
[ "$(field "$system_info" VolumeUUID)" = '__SYSTEM__' ] || fail 'Wrong System UUID'
[ "$(field "$system_info" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong System group'
[ "$(field "$system_info" APFSContainerReference)" = "$container" ] || fail 'Test volumes are in different containers'
[ "$(field "$system_info" FileVault)" = false ] || fail 'System FileVault must be off'
[ "$(field "$system_info" Sealed)" = No ] || fail 'Test System seal state changed'
[ "$(field "$system_info" Bootable)" = true ] || fail 'Test System is not bootable'
system_device=$(field "$system_info" DeviceIdentifier) || fail 'Test System device unavailable'
valid_device "$system_device" || fail 'Test System device identifier is invalid'
system_mount=$(field "$system_info" MountPoint 2>/dev/null || :)
if [ -z "$system_mount" ]; then
    /usr/sbin/diskutil mount readOnly "$system_device" >/dev/null || fail 'Could not mount exact test System read-only'
    system_info=$(/usr/sbin/diskutil info -plist '__SYSTEM__') || fail 'Test System unavailable after mount'
    [ "$(field "$system_info" VolumeUUID)" = '__SYSTEM__' ] || fail 'Wrong System UUID after mount'
    [ "$(field "$system_info" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Wrong System group after mount'
    [ "$(field "$system_info" APFSContainerReference)" = "$container" ] || fail 'Wrong System container after mount'
    [ "$(field "$system_info" DeviceIdentifier)" = "$system_device" ] || fail 'System device changed after mount'
    system_mount=$(field "$system_info" MountPoint) || fail 'Test System mount missing after mount'
fi
case "$system_mount" in /Volumes/*) ;; *) fail 'Test System is not mounted in /Volumes' ;; esac
[ -d "$system_mount" ] && [ ! -L "$system_mount" ] || fail 'System mount is unsafe'
mounted=$(/usr/sbin/diskutil info -plist "$system_mount") || fail 'System mount unavailable'
[ "$(field "$mounted" VolumeUUID)" = '__SYSTEM__' ] || fail 'System mount identity changed'
[ "$(field "$mounted" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'System mount group changed'
[ "$(field "$mounted" APFSContainerReference)" = "$container" ] || fail 'System mount container changed'
[ "$(field "$mounted" MountPoint)" = "$system_mount" ] || fail 'System mount point changed'
[ "$(field "$mounted" DeviceIdentifier)" = "$system_device" ] || fail 'System mount device changed'
[ "$(field "$mounted" WritableVolume)" = false ] || fail 'Test System is not read-only'
version=$system_mount/System/Library/CoreServices/SystemVersion.plist
if [ ! -f "$version" ] && [ -f "$system_mount/.IAPhysicalMedia" ]; then
    version=$system_mount/System/Library/CoreServices/SystemVersion-disabled.plist
fi
[ "$(/usr/libexec/PlistBuddy -c 'Print :ProductBuildVersion' "$version" 2>/dev/null)" = '__BUILD__' ] || fail 'Wrong target macOS build'
payload=$data/__PAYLOAD__
[ -d "$payload" ] && [ ! -L "$payload" ] || fail 'XNU control payload missing or unsafe'
[ "$(/usr/bin/stat -f '%u:%g:%Lp' "$payload")" = '0:0:755' ] || fail 'XNU control payload is not protected'
regular_root_file() {
    [ -f "$1" ] && [ ! -L "$1" ] &&
        [ "$(/usr/bin/stat -f '%u:%g' "$1" 2>/dev/null)" = '0:0' ] ||
        fail "Pinned file is missing or unsafe: $1"
}
verify_pins() {
    regular_root_file "$data/stock"
    [ "$(/usr/bin/stat -f '%Lp' "$data/stock")" = 755 ] || fail 'Stock command mode changed'
    regular_root_file "$payload/sha256"
    [ "$(/usr/bin/stat -f '%Lp' "$payload/sha256")" = 755 ] || fail 'SHA helper mode changed'
    [ "$("$payload/sha256" "$payload/sha256")" = '__TOOL_SHA__' ] || fail 'SHA helper changed'
    regular_root_file "$payload/payload-receipt.json"
    [ "$(/usr/bin/stat -f '%Lp' "$payload/payload-receipt.json")" = 644 ] || fail 'XNU receipt mode changed'
    [ "$("$payload/sha256" "$payload/payload-receipt.json")" = '__RECEIPT_SHA__' ] || fail 'XNU receipt changed'
    regular_root_file "$payload/control.kc"
    [ "$(/usr/bin/stat -f '%Lp' "$payload/control.kc")" = 644 ] || fail 'XNU KC mode changed'
    [ "$("$payload/sha256" "$payload/control.kc")" = '__KC_SHA__' ] || fail 'XNU KC changed'
    [ "$(/usr/bin/stat -f '%z' "$payload/control.kc")" = '__KC_SIZE__' ] || fail 'XNU KC size changed'
}
paired_permissive() {
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'one true recoveryOS' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'OS Pairing Status[[:space:]]*:[[:space:]]*Paired([[:space:]]|$)' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*Security Mode:[[:space:]]*Permissive([[:space:]]+Security)?([[:space:]]*\(smb0[[:space:]]*&&[[:space:]]*smb1\):[[:space:]]*1)?[[:space:]]*$'
}
policy_ok() {
    paired_permissive "$1" &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*CustomKC or fuOS Image4 Hash[[:space:]]+\(coih\):[[:space:]]*__M1N1_COIH__[[:space:]]*$'
}
restore_ready() {
    preboot=''
    index=0
    while preboot_id=$(field "$container_info" "Containers.0.Volumes.$index.APFSVolumeUUID"); do
        role=$(field "$container_info" "Containers.0.Volumes.$index.Roles.0" 2>/dev/null || :)
        if [ "$role" = Preboot ]; then
            [ -z "$preboot" ] || fail 'Multiple Preboot volumes in test container'
            preboot=$preboot_id
        fi
        index=$((index + 1))
    done
    [ -n "$preboot" ] || fail 'Test container has no Preboot volume'
    preboot_info=$(/usr/sbin/diskutil info -plist "$preboot") || fail 'Preboot unavailable'
    [ "$(field "$preboot_info" VolumeUUID)" = "$preboot" ] || fail 'Preboot identity changed'
    [ "$(field "$preboot_info" APFSContainerReference)" = "$container" ] || fail 'Preboot container changed'
    preboot_device=$(field "$preboot_info" DeviceIdentifier) || fail 'Preboot device unavailable'
    valid_device "$preboot_device" || fail 'Invalid Preboot device'
    preboot_mount=$(field "$preboot_info" MountPoint 2>/dev/null || :)
    if [ -z "$preboot_mount" ]; then
        /usr/sbin/diskutil mount "$preboot_device" >/dev/null || fail 'Could not mount exact Preboot'
        preboot_info=$(/usr/sbin/diskutil info -plist "$preboot") || fail 'Preboot unavailable after mount'
        [ "$(field "$preboot_info" VolumeUUID)" = "$preboot" ] || fail 'Preboot identity changed after mount'
        [ "$(field "$preboot_info" APFSContainerReference)" = "$container" ] || fail 'Preboot container changed after mount'
        [ "$(field "$preboot_info" DeviceIdentifier)" = "$preboot_device" ] || fail 'Preboot device changed after mount'
        preboot_mount=$(field "$preboot_info" MountPoint) || fail 'Preboot mount missing after mount'
    fi
    case "$preboot_mount" in /Volumes/*) ;; *) fail 'Preboot is not mounted in /Volumes' ;; esac
    [ -d "$preboot_mount" ] && [ ! -L "$preboot_mount" ] || fail 'Preboot mount is unsafe'
    preboot_mounted=$(/usr/sbin/diskutil info -plist "$preboot_mount") || fail 'Preboot mount unavailable'
    [ "$(field "$preboot_mounted" VolumeUUID)" = "$preboot" ] || fail 'Preboot mount identity changed'
    [ "$(field "$preboot_mounted" APFSContainerReference)" = "$container" ] || fail 'Preboot mount container changed'
    [ "$(field "$preboot_mounted" MountPoint)" = "$preboot_mount" ] || fail 'Preboot mount point changed'
    restore=$preboot_mount/__GROUP__/Restore
    [ -d "$restore" ] && [ ! -L "$restore" ] || fail 'Test group Restore directory missing'
    ticket=$restore/apticket.j414cap.im4m
    source=$restore/Firmware/Manifests/restore/macOS\ Customer\ Software\ Update/apticket.j414cap.im4m
    [ -s "$source" ] && [ ! -L "$source" ] || fail 'Staged global restore manifest missing'
    [ -s "$ticket" ] && [ ! -L "$ticket" ] || fail 'Root restore manifest missing'
    [ "$("$payload/sha256" "$source")" = "$("$payload/sha256" "$ticket")" ] || fail 'Root restore manifest differs from source'
    personalized=no
    for file in "$restore"/apticket.j414cap.*.im4m; do
        identifier=${file##*/apticket.j414cap.}
        identifier=${identifier%.im4m}
        case "$identifier" in ''|*[!0123456789abcdefABCDEF]*) continue ;; esac
        if [ -s "$file" ] && [ ! -L "$file" ]; then personalized=yes; fi
    done
    [ "$personalized" = yes ] || fail 'Personalized restore ticket missing'
    boot_tree=$preboot_mount/__GROUP__/boot
    [ -d "$boot_tree" ] && [ ! -L "$boot_tree" ] || fail 'Test group boot tree missing'
}
verify_pins
restore_ready
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not read exact test-group policy'
policy_ok "$policy" || fail 'Recovery pairing, Permissive mode, or current m1n1 object changed'
printf '%s\n' 'STOCK XNU CONTROL ONLY: this selects the exact extracted 25F80 kernel.' \
    'The test System lacks launchd, so a launchd panic would be useful proof.' \
    'It does not boot Arch. Guarded install can restore the unproven Arch candidate.' \
    'Type BOOT to configure the exact RDXNU-Test System volume.'
printf '%s' 'Confirmation: ' >&2
IFS= read -r answer </dev/tty || fail 'No interactive confirmation'
[ "$answer" = BOOT ] || fail 'Confirmation did not match'
verify_pins
restore_ready
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not re-read exact test-group policy'
policy_ok "$policy" || fail 'Policy changed before stock configure'
data_again=$(/usr/sbin/diskutil info -plist "$data") || fail 'Data mount disappeared'
[ "$(field "$data_again" VolumeUUID)" = '__GROUP__' ] || fail 'Data UUID changed'
[ "$(field "$data_again" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Data group changed'
[ "$(field "$data_again" APFSContainerReference)" = "$container" ] || fail 'Data container changed'
[ "$(field "$data_again" MountPoint)" = "$data" ] || fail 'Data mount path changed'
container_again=$(/usr/sbin/diskutil apfs list -plist "$container") || fail 'Container disappeared'
[ "$(field "$container_again" Containers.0.APFSContainerUUID)" = '__CONTAINER__' ] || fail 'Container UUID changed'
system_again=$(/usr/sbin/diskutil info -plist "$system_mount") || fail 'Test System mount disappeared'
[ "$(field "$system_again" VolumeUUID)" = '__SYSTEM__' ] || fail 'Test System mount identity changed'
[ "$(field "$system_again" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Test System group changed'
[ "$(field "$system_again" APFSContainerReference)" = "$container" ] || fail 'Test System container changed'
[ "$(field "$system_again" MountPoint)" = "$system_mount" ] || fail 'Test System mount path changed'
[ "$(field "$system_again" DeviceIdentifier)" = "$system_device" ] || fail 'Test System device changed'
[ "$(field "$system_again" WritableVolume)" = false ] || fail 'Test System became writable'
/usr/bin/kmutil configure-boot --compress --volume "$system_mount" --custom-boot-object "$payload/control.kc" || fail 'Stock configure-boot failed'
after=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not verify changed test-group policy'
paired_permissive "$after" || fail 'Recovery pairing or Permissive mode changed after configure'
new_coih=$(printf '%s\n' "$after" | /usr/bin/sed -nE 's/^[[:space:]]*CustomKC or fuOS Image4 Hash[[:space:]]+\(coih\):[[:space:]]*([[:xdigit:]]{96})[[:space:]]*$/\1/p')
case "$new_coih" in ''|*[!0123456789abcdefABCDEF]*) fail 'New custom boot hash missing or ambiguous' ;; esac
[ "${#new_coih}" -eq 96 ] || fail 'New custom boot hash is invalid or ambiguous'
new_coih_upper=$(printf '%s' "$new_coih" | /usr/bin/tr '[:lower:]' '[:upper:]')
[ "$new_coih_upper" != '__M1N1_COIH__' ] || fail 'Custom boot hash did not change'
active_file=$boot_tree/active
[ -f "$active_file" ] && [ ! -L "$active_file" ] || fail 'Active test boot entry missing'
active_name=$(/bin/cat "$active_file") || fail 'Could not read active test boot entry'
case "$active_name" in ''|*[!0123456789abcdefABCDEF]*) fail 'Invalid active test boot entry' ;; esac
[ "${#active_name}" -eq 96 ] || fail 'Invalid active test boot entry length'
object=$boot_tree/$active_name/System/Library/Caches/com.apple.kernelcaches/kernelcache.custom.$new_coih_upper
[ -f "$object" ] && [ ! -L "$object" ] && [ -s "$object" ] || fail 'New Preboot object missing'
[ "$(/usr/bin/stat -f '%u' "$object")" = 0 ] || fail 'New Preboot object is not root-owned'
verify_pins
printf 'RDXNU_STOCK configured=1 kernel_uuid=__KERNEL_UUID__ previous_coih=__M1N1_COIH__ new_coih=%s physical_boot_proven=0 arch_boot_proven=0\n' "$new_coih"
printf '%s\n' 'After one screen-photo trial, existing guarded install can restore the unproven Arch candidate in paired Recovery.'
'''
    replacements = {
        '__MODEL__': volume.MODEL,
        '__GROUP__': volume.TEST_GROUP,
        '__SYSTEM__': volume.TEST_SYSTEM,
        '__CONTAINER__': volume.CONTAINER_UUID,
        '__BUILD__': volume.BUILD,
        '__PAYLOAD__': PAYLOAD,
        '__TOOL_SHA__': SHA_TOOL_SHA256,
        '__RECEIPT_SHA__': receipt_sha256,
        '__KC_SHA__': COLLECTION_SHA256,
        '__KC_SIZE__': str(STOCK_KC.stat().st_size),
        '__KERNEL_UUID__': KERNEL_UUID,
        '__M1N1_COIH__': M1N1_COIH,
    }
    for marker, value in replacements.items():
        if marker not in script:
            raise ValueError(f'stock command marker changed: {marker}')
        script = script.replace(marker, value)
    if re.search(r'__[A-Z_]+__', script):
        raise ValueError('unreplaced stock command marker')
    # The command verifies its root ownership and mode. A command cannot
    # self-hash without a fixed point; the publisher pins its complete bytes.
    return script.encode('ascii')


def target_check():
    current = volume.container()
    data = volume.expected_volume(DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    system = volume.expected_volume(Path('/Volumes/RDXNU-Test'),
                                    volume.TEST_SYSTEM, volume.TEST_GROUP)
    if (data.get('APFSContainerReference') != current.get('ContainerReference') or
            system.get('APFSContainerReference') != current.get('ContainerReference') or
            data.get('FileVault') is not False or
            system.get('FileVault') is not False or
            system.get('Sealed') != 'No' or
            system.get('Bootable') is not True or
            system.get('WritableVolume') is not False or
            not data.get('WritableVolume')):
        raise ValueError('test volume identity or state changed')
    running = subprocess.check_output(['/usr/sbin/sysctl', '-n', 'kern.uuid'],
                                      text=True).strip().upper()
    if running != KERNEL_UUID:
        raise ValueError('booted macOS kernel UUID differs from pinned stock KC')
    policy = subprocess.check_output(['/usr/bin/bputil', '-d', '-v', volume.TEST_GROUP],
                                     text=True)
    coih = re.findall(r'(?im)^\s*CustomKC or fuOS Image4 Hash\s+\(coih\):\s*'
                      r'([0-9A-Fa-f]{96})\s*$', policy)
    if len(coih) != 1 or coih[0].upper() != M1N1_COIH:
        raise ValueError('test group does not select the pinned current m1n1 object')
    return data


def file_state(path, expected, mode):
    try:
        info = path.lstat()
    except FileNotFoundError:
        return 'absent'
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or info.st_gid != 0 or
            stat.S_IMODE(info.st_mode) != mode or info.st_size != len(expected) or
            path.read_bytes() != expected):
        return 'conflict'
    return 'verified'


def payload_state(receipt_bytes):
    path = DATA / PAYLOAD
    try:
        info = path.lstat()
    except FileNotFoundError:
        return 'absent'
    if (not stat.S_ISDIR(info.st_mode) or info.st_uid != 0 or info.st_gid != 0 or
            stat.S_IMODE(info.st_mode) != 0o755):
        return 'conflict'
    expected = {'control.kc': (STOCK_KC.stat().st_size, COLLECTION_SHA256),
                'sha256': (boot.SHA_HELPER.stat().st_size, SHA_TOOL_SHA256),
                'payload-receipt.json': (len(receipt_bytes),
                                         hashlib.sha256(receipt_bytes).hexdigest())}
    try:
        if {item.name for item in path.iterdir()} != set(FILES):
            return 'conflict'
        for name, (size, sha) in expected.items():
            file = path / name
            child = file.lstat()
            if (not stat.S_ISREG(child.st_mode) or child.st_uid != 0 or child.st_gid != 0 or
                    stat.S_IMODE(child.st_mode) != FILES[name] or
                    child.st_size != size or digest(file) != sha):
                return 'conflict'
    except (OSError, ValueError):
        return 'conflict'
    return 'verified'


def inspect():
    sources, files, receipt_bytes = sources_and_receipt()
    target_check()
    fd = secure._open_data_root()
    os.close(fd)
    expected = command_bytes(files, hashlib.sha256(receipt_bytes).hexdigest())
    return ({'schema': 1, 'action': 'stage stock XNU control only',
             'collection_sha256': COLLECTION_SHA256,
             'kernel_uuid': KERNEL_UUID,
             'current_m1n1_coih': M1N1_COIH,
             'payload': str(DATA / PAYLOAD),
             'payload_state': payload_state(receipt_bytes),
             'command': "sh '/Volumes/RDXNU-Test - Data/stock'",
             'command_state': file_state(DATA / COMMAND, expected, 0o755),
             'command_sha256': hashlib.sha256(expected).hexdigest(),
             'boot_configured': False, 'startup_changed': False,
             'physical_boot_proven': False, 'arch_boot_proven': False}, sources, files,
            receipt_bytes, expected)


def _write_file(fd, name, source, contents, sha, mode):
    handle = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                     0o600, dir_fd=fd)
    source_fd = None
    try:
        source_fd = os.open(source, os.O_RDONLY | os.O_NOFOLLOW) if source else None
        blocks = iter(lambda: os.read(source_fd, BLOCK), b'') if source_fd is not None else (contents,)
        result = hashlib.sha256()
        for block in blocks:
            result.update(block)
            view = memoryview(block)
            while view:
                written = os.write(handle, view)
                if written <= 0:
                    raise OSError('short write while staging xnu control')
                view = view[written:]
        if result.hexdigest() != sha:
            raise ValueError(f'xnu source changed during copy: {name}')
        os.fchown(handle, 0, 0)
        os.fchmod(handle, mode)
        os.fsync(handle)
    finally:
        if source_fd is not None:
            os.close(source_fd)
        os.close(handle)


def _remove_directory(parent_fd, name, inode):
    try:
        info = os.stat(name, dir_fd=parent_fd, follow_symlinks=False)
    except FileNotFoundError:
        return
    if (info.st_dev, info.st_ino) != inode or not stat.S_ISDIR(info.st_mode):
        return
    child_fd = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                       dir_fd=parent_fd)
    try:
        children = os.listdir(child_fd)
        if any(child not in FILES for child in children):
            raise ValueError('xnu staging directory gained an unexpected entry')
        for child in children:
            os.unlink(child, dir_fd=child_fd)
    finally:
        os.close(child_fd)
    os.rmdir(name, dir_fd=parent_fd)
    os.fsync(parent_fd)


def publish():
    if os.geteuid() != 0:
        raise PermissionError('xnu control publication requires root')
    plan, sources, files, receipt, command = inspect()
    if plan['payload_state'] == 'conflict' or plan['command_state'] == 'conflict':
        raise ValueError('unexpected xnu payload or command exists')
    if plan['payload_state'] == 'absent' and plan['command_state'] != 'absent':
        raise ValueError('xnu command exists without payload')
    parent_fd = secure._open_data_root()
    temp_dir = '.rdxnu-xnu-payload-' + uuid.uuid4().hex
    temp_cmd = '.rdxnu-xnu-command-' + uuid.uuid4().hex
    made_dir = None
    made_cmd = None
    try:
        if plan['payload_state'] == 'absent':
            os.mkdir(temp_dir, 0o700, dir_fd=parent_fd)
            temp_info = os.stat(temp_dir, dir_fd=parent_fd, follow_symlinks=False)
            made_dir = (temp_info.st_dev, temp_info.st_ino)
            child_fd = os.open(temp_dir, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                               dir_fd=parent_fd)
            try:
                if (os.fstat(child_fd).st_dev, os.fstat(child_fd).st_ino) != made_dir:
                    raise ValueError('xnu staging directory changed')
                for name, source in sources.items():
                    _write_file(child_fd, name, source, None, files[name]['sha256'], FILES[name])
                _write_file(child_fd, 'payload-receipt.json', None, receipt,
                            hashlib.sha256(receipt).hexdigest(), FILES['payload-receipt.json'])
                os.fchown(child_fd, 0, 0)
                os.fchmod(child_fd, 0o755)
                os.fsync(child_fd)
            finally:
                os.close(child_fd)
            secure._assert_data_root_fd(parent_fd)
            target_check()
            secure._exclusive_rename(parent_fd, temp_dir, PAYLOAD)
            temp_dir = None
            os.fsync(parent_fd)
        if plan['command_state'] == 'absent':
            _write_file(parent_fd, temp_cmd, None, command,
                        hashlib.sha256(command).hexdigest(), 0o755)
            info = os.stat(temp_cmd, dir_fd=parent_fd, follow_symlinks=False)
            made_cmd = (info.st_dev, info.st_ino)
            secure._assert_data_root_fd(parent_fd)
            target_check()
            os.link(temp_cmd, COMMAND, src_dir_fd=parent_fd, dst_dir_fd=parent_fd,
                    follow_symlinks=False)
            os.fsync(parent_fd)
            os.unlink(temp_cmd, dir_fd=parent_fd)
            temp_cmd = None
        result = inspect()[0]
        if result['payload_state'] != 'verified' or result['command_state'] != 'verified':
            raise ValueError('published xnu control failed verification')
        return dict(result, publication_state='published')
    except Exception:
        if made_cmd is not None:
            try:
                info = os.stat(COMMAND, dir_fd=parent_fd, follow_symlinks=False)
                if (info.st_dev, info.st_ino) == made_cmd:
                    os.unlink(COMMAND, dir_fd=parent_fd)
            except FileNotFoundError:
                pass
        if made_dir is not None:
            _remove_directory(parent_fd, PAYLOAD if temp_dir is None else temp_dir,
                              made_dir)
        raise
    finally:
        if temp_cmd is not None:
            try:
                os.unlink(temp_cmd, dir_fd=parent_fd)
            except FileNotFoundError:
                pass
        os.close(parent_fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', action='store_true',
                        help='root-only publication on exact test Data without boot changes')
    parser.add_argument('--render-command', metavar='PATH',
                        help='write an offline copy of the guarded Recovery command')
    args = parser.parse_args()
    try:
        if args.render_command:
            _sources, files, receipt = sources_and_receipt()
            result = command_bytes(files, hashlib.sha256(receipt).hexdigest())
            target = Path(args.render_command)
            if target.exists() or target.is_symlink():
                raise ValueError('offline command output already exists')
            target.write_bytes(result)
            target.chmod(0o755)
            print(json.dumps({'command': str(target),
                              'sha256': hashlib.sha256(result).hexdigest(),
                              'boot_configured': False}, indent=2))
        else:
            print(json.dumps(publish() if args.stage else inspect()[0], indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'RDXNU stock XNU control staging failed: {error}\n')


if __name__ == '__main__':
    main()
