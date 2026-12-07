#!/usr/bin/env python3
"""Inspect or explicitly publish the separate console/root diagnostic Recovery payload.

The default action is read-only. ``--publish`` secures the exact test Data
volume root and copies only verified, pinned diagnostic files there, creating
a short ``diag2`` command. Publication does not run kmutil, change a policy,
select a startup disk, or reboot. The generated command requires paired One
True Recovery and a typed DIAG confirmation before configuring this
*diagnostic* kernel. It is not an Arch boot candidate.
"""

import argparse
import ctypes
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


SOURCE = volume.ABI / 'out/physical-handoff/console-root-diagnostic'
DATA = boot.DATA
COMMAND = 'diag2'
KERNEL_UUID = '10E3C5F1-7E0C-30BC-92B1-A4C1DD664CB6'
COLLECTION_SHA256 = 'e3019f95eceafaaec983ac4521cc4d0898f225ed0db95c76b3a503ebce519519'
KERNEL_SHA256 = '3b625bdb49529001a1cd33f7407281d6f1e8c4de5f954c8eef8d7c8050b3e6fe'
SHA_TOOL_SHA256 = '3c5f16750cd469a8b2356a6a8f2781f6a2f1dfca491dd58c41137472a0c8c06f'
ARCH_COIH = ('50C3100AD568E3FF43EF5372F065265D867B3D67E23BFB20FF8EED6311518D5'
             'BE86FADF8399D82773DAE69D553BB6F28')
PAYLOAD = ('rdxnu-console-root-diagnostic-' + KERNEL_UUID.lower() + '-' +
           COLLECTION_SHA256[:16])
TEMP_PREFIX = '.rdxnu-console-root-'
COMMAND_TEMP_PREFIX = '.rdxnu-diag-'
RENAME_EXCL = 0x00000004  # macOS renameatx_np(2)
BLOCK = 8 * 1024 * 1024
TRUSTED_DATA_ROOT = (0, 0, 0o755)
RECORDED_DATA_ROOT = (501, 20, 0o775)
FILES = {
    'console-root-diagnostic.kc': 0o644,
    'console-root-diagnostic.json': 0o644,
    'console-root-verification.json': 0o644,
    'diagnostic-kernel.json': 0o644,
    'sha256': 0o755,
    'payload-receipt.json': 0o644,
}
MARKERS = [
    'RDXNU DIAG C1 console initialized',
    'RDXNU DIAG M1 pre-root mount',
    'RDXNU DIAG M2 root mounted',
]


def digest(path):
    sha = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(BLOCK), b''):
            sha.update(block)
    return sha.hexdigest()


def regular(path):
    if not stat.S_ISREG(path.lstat().st_mode):
        raise ValueError(f'expected a real regular file: {path}')
    return path


def source_inventory(source=SOURCE, sha_tool=None):
    """Reject a changed diagnostic candidate before rendering any command."""
    source = Path(source)
    if source.resolve(strict=True) != SOURCE.resolve(strict=True):
        raise ValueError('diagnostic source is not the pinned build')
    sha_tool = Path(sha_tool) if sha_tool is not None else boot.SHA_HELPER
    link_path = regular(source / 'console-root-diagnostic.json')
    verify_path = regular(source / 'console-root-verification.json')
    kernel_path = regular(source / 'diagnostic-kernel.json')
    collection_path = regular(source / 'console-root-diagnostic.kc')
    tool_path = regular(sha_tool)
    link = json.loads(link_path.read_text())
    verification = json.loads(verify_path.read_text())
    kernel = json.loads(kernel_path.read_text())
    checks = (
        link.get('schema') == 1,
        link.get('state') == 'linked-offline',
        link.get('model') == volume.MODEL,
        link.get('board') == 'j414cap',
        link.get('machine') == 'T6020',
        link.get('build') == volume.BUILD,
        link.get('kernel_uuid') == KERNEL_UUID,
        link.get('kernel_sha256') == KERNEL_SHA256,
        link.get('collection_sha256') == COLLECTION_SHA256,
        link.get('entries') == 357,
        link.get('stock_driver_uuid_count') == 356,
        link.get('exact_stock_ids') is True,
        link.get('unchanged_stock_driver_uuids') is True,
        link.get('kmutil_inspect_passed') is True,
        link.get('diagnostic_markers') == MARKERS,
        link.get('physical_boot_observed') is False,
        link.get('installed') is False,
        verification.get('schema') == 1,
        verification.get('verified') is True,
        verification.get('kernel_uuid') == KERNEL_UUID,
        verification.get('kernel_sha256') == KERNEL_SHA256,
        verification.get('collection_sha256') == COLLECTION_SHA256,
        verification.get('fileset_entries') == 357,
        verification.get('unchanged_stock_driver_uuids') is True,
        verification.get('all_three_markers_in_kernel') is True,
        verification.get('text_mode_requested') is True,
        verification.get('isolated_source_restored') is True,
        verification.get('kmutil_inspect_passed') is True,
        verification.get('physical_boot_observed') is False,
        verification.get('installed') is False,
        kernel.get('schema') == 1,
        kernel.get('state') == 'compiled-offline',
        kernel.get('model') == volume.MODEL,
        kernel.get('board') == 'j414cap',
        kernel.get('machine') == 'T6020',
        kernel.get('build') == volume.BUILD,
        kernel.get('kernel_sha256') == KERNEL_SHA256,
        kernel.get('diagnostic_overlay', {}).get('text_mode_requested') is True,
        kernel.get('linked_collection_proof') is False,
        kernel.get('physical_boot_observed') is False,
        kernel.get('installed') is False,
        link.get('source_receipt_sha256') == digest(kernel_path),
    )
    if not all(checks):
        raise ValueError('diagnostic link, build, or independent verification receipt changed')
    if digest(collection_path) != COLLECTION_SHA256:
        raise ValueError('diagnostic kernel collection changed')
    if digest(tool_path) != SHA_TOOL_SHA256:
        raise ValueError('Recovery SHA-256 helper changed')
    sources = {
        'console-root-diagnostic.kc': collection_path,
        'console-root-diagnostic.json': link_path,
        'console-root-verification.json': verify_path,
        'diagnostic-kernel.json': kernel_path,
        'sha256': tool_path,
    }
    files = {name: {'size': path.stat().st_size, 'sha256': digest(path),
                    'mode': oct(FILES[name])}
             for name, path in sources.items()}
    receipt = {
        'schema': 1,
        'state': 'staged-diagnostic-only',
        'model': volume.MODEL,
        'board': 'j414cap',
        'machine': 'T6020',
        'build': volume.BUILD,
        'kernel_uuid': KERNEL_UUID,
        'kernel_sha256': KERNEL_SHA256,
        'collection_sha256': COLLECTION_SHA256,
        'arch_coih_before_diagnostic': ARCH_COIH,
        'system_uuid': volume.TEST_SYSTEM,
        'data_uuid': volume.TEST_GROUP,
        'group_uuid': volume.TEST_GROUP,
        'container_uuid': volume.CONTAINER_UUID,
        'files': files,
        'physical_boot_observed': False,
        'arch_boot_proven': False,
    }
    receipt_bytes = (json.dumps(receipt, indent=2, sort_keys=True) + '\n').encode('ascii')
    return sources, files, receipt_bytes


def command_bytes(files, receipt_sha256):
    """Render the exact, self-verifying paired-Recovery command offline."""
    if set(files) != set(FILES) - {'payload-receipt.json'}:
        raise ValueError('diagnostic payload file set changed')
    pins = {'receipt': receipt_sha256}
    for name, item in files.items():
        if item.get('mode') != oct(FILES[name]) or not isinstance(item.get('size'), int):
            raise ValueError(f'invalid diagnostic file record: {name}')
        pins[name] = item.get('sha256')
    if any(not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value)
           for value in pins.values()):
        raise ValueError('invalid diagnostic SHA-256 pin')
    if (pins['console-root-diagnostic.kc'] != COLLECTION_SHA256 or
            pins['sha256'] != SHA_TOOL_SHA256):
        raise ValueError('diagnostic KC or SHA helper does not match its fixed pin')
    script = r'''#!/bin/sh
# Generated RDXNU console/root diagnostic command for one exact test Mac.
# This is a diagnostic kernel, not Arch boot. Run `install` again afterward
# from paired Recovery to restore the pinned Arch candidate.
set -eu
fail() { printf 'RDXNU_DIAG_FAIL %s\n' "$*" >&2; exit 2; }
[ "$(/usr/bin/id -u)" = 0 ] || fail 'Run as root in paired Recovery'
[ "$(/usr/sbin/sysctl -n kern.hv_vmm_present)" = 0 ] || fail 'Physical Mac required'
[ "$(/usr/sbin/sysctl -n hw.model)" = '__MODEL__' ] || fail 'Wrong Mac model'
target_type=$(/usr/sbin/sysctl -n hw.targettype 2>/dev/null | /usr/bin/tr '[:upper:]' '[:lower:]' || :)
case "$target_type" in ''|j414cap|j414c) ;; *) fail 'Wrong Mac board' ;; esac
data=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || fail 'Data path unavailable'
[ "$data" = '/Volumes/RDXNU-Test - Data' ] && [ ! -L "$data" ] || fail 'Wrong Data mount path'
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
version=$system_mount/System/Library/CoreServices/SystemVersion.plist
if [ ! -f "$version" ] && [ -f "$system_mount/.IAPhysicalMedia" ]; then
    version=$system_mount/System/Library/CoreServices/SystemVersion-disabled.plist
fi
[ "$(/usr/libexec/PlistBuddy -c 'Print :ProductBuildVersion' "$version" 2>/dev/null)" = '__BUILD__' ] || fail 'Wrong target macOS build'
payload=$data/__PAYLOAD__
[ -d "$payload" ] && [ ! -L "$payload" ] || fail 'Diagnostic payload missing or unsafe'
[ "$(/usr/bin/stat -f '%u' "$payload")" = 0 ] || fail 'Diagnostic payload is not root-owned'
regular_root_file() {
    [ -f "$1" ] && [ ! -L "$1" ] &&
        [ "$(/usr/bin/stat -f '%u' "$1" 2>/dev/null)" = 0 ] ||
        fail "Pinned file is missing or unsafe: $1"
}
verify_pins() {
    regular_root_file "$payload/sha256"
    [ "$("$payload/sha256" "$payload/sha256")" = '__TOOL_SHA__' ] || fail 'SHA helper changed'
    regular_root_file "$payload/payload-receipt.json"
    [ "$("$payload/sha256" "$payload/payload-receipt.json")" = '__RECEIPT_SHA__' ] || fail 'Diagnostic receipt changed'
    regular_root_file "$payload/console-root-diagnostic.kc"
    [ "$("$payload/sha256" "$payload/console-root-diagnostic.kc")" = '__KC_SHA__' ] || fail 'Diagnostic KC changed'
    regular_root_file "$payload/console-root-diagnostic.json"
    [ "$("$payload/sha256" "$payload/console-root-diagnostic.json")" = '__LINK_SHA__' ] || fail 'Link receipt changed'
    regular_root_file "$payload/console-root-verification.json"
    [ "$("$payload/sha256" "$payload/console-root-verification.json")" = '__VERIFY_SHA__' ] || fail 'Verification receipt changed'
    regular_root_file "$payload/diagnostic-kernel.json"
    [ "$("$payload/sha256" "$payload/diagnostic-kernel.json")" = '__KERNEL_SHA__' ] || fail 'Build receipt changed'
    /usr/bin/grep -Fqx '  "kernel_uuid": "__UUID__",' "$payload/payload-receipt.json" || fail 'Diagnostic UUID receipt changed'
    /usr/bin/grep -Fqx '  "collection_sha256": "__KC_SHA__",' "$payload/payload-receipt.json" || fail 'Diagnostic digest receipt changed'
}
restore_ready() {
    preboot=''
    index=0
    while preboot_id=$(field "$container_info" "Containers.0.Volumes.$index.APFSVolumeUUID"); do
        role=$(field "$container_info" "Containers.0.Volumes.$index.Roles.0" 2>/dev/null || :)
        if [ "$role" = Preboot ]; then
            [ -z "$preboot" ] || fail 'Multiple Preboot volumes in the test container'
            preboot=$preboot_id
        fi
        index=$((index + 1))
    done
    [ -n "$preboot" ] || fail 'Test container has no Preboot volume'
    preboot_info=$(/usr/sbin/diskutil info -plist "$preboot") || fail 'Preboot volume unavailable'
    [ "$(field "$preboot_info" VolumeUUID)" = "$preboot" ] || fail 'Preboot identity changed'
    [ "$(field "$preboot_info" APFSContainerReference)" = "$container" ] || fail 'Preboot container changed'
    preboot_device=$(field "$preboot_info" DeviceIdentifier) || fail 'Preboot device unavailable'
    valid_device "$preboot_device" || fail 'Preboot device identifier is invalid'
    preboot_mount=$(field "$preboot_info" MountPoint 2>/dev/null || :)
    if [ -z "$preboot_mount" ]; then
        /usr/sbin/diskutil mount "$preboot_device" >/dev/null || fail 'Could not mount exact test Preboot'
        preboot_info=$(/usr/sbin/diskutil info -plist "$preboot") || fail 'Preboot unavailable after mount'
        [ "$(field "$preboot_info" VolumeUUID)" = "$preboot" ] || fail 'Preboot identity changed after mount'
        [ "$(field "$preboot_info" APFSContainerReference)" = "$container" ] || fail 'Preboot container changed after mount'
        [ "$(field "$preboot_info" DeviceIdentifier)" = "$preboot_device" ] || fail 'Preboot device changed after mount'
        preboot_mount=$(field "$preboot_info" MountPoint) || fail 'Preboot mount missing after mount'
    fi
    case "$preboot_mount" in /Volumes/*) ;; *) fail 'Test Preboot is not mounted in /Volumes' ;; esac
    [ -d "$preboot_mount" ] && [ ! -L "$preboot_mount" ] || fail 'Preboot mount is unsafe'
    preboot_mounted=$(/usr/sbin/diskutil info -plist "$preboot_mount") || fail 'Preboot mount unavailable'
    [ "$(field "$preboot_mounted" VolumeUUID)" = "$preboot" ] || fail 'Preboot mount identity changed'
    [ "$(field "$preboot_mounted" APFSContainerReference)" = "$container" ] || fail 'Preboot mount container changed'
    [ "$(field "$preboot_mounted" MountPoint)" = "$preboot_mount" ] || fail 'Preboot mount point changed'
    [ "$(field "$preboot_mounted" DeviceIdentifier)" = "$preboot_device" ] || fail 'Preboot mount device changed'
    [ -d "$preboot_mount/__GROUP__" ] && [ ! -L "$preboot_mount/__GROUP__" ] || fail 'Test group Restore tree missing'
    restore=$preboot_mount/__GROUP__/Restore
    [ -d "$restore" ] && [ ! -L "$restore" ] || fail 'Test group Restore directory missing'
    ticket=$restore/apticket.j414cap.im4m
    source=$restore/Firmware/Manifests/restore/macOS\ Customer\ Software\ Update/apticket.j414cap.im4m
    [ -s "$source" ] && [ ! -L "$source" ] || fail 'Staged global restore manifest missing'
    [ -s "$ticket" ] && [ ! -L "$ticket" ] || fail 'Root restore manifest missing'
    personalized=no
    for file in "$restore"/apticket.j414cap.*.im4m; do
        identifier=${file##*/apticket.j414cap.}
        identifier=${identifier%.im4m}
        case "$identifier" in ''|*[!0123456789abcdefABCDEF]*) continue ;; esac
        if [ -s "$file" ] && [ ! -L "$file" ]; then personalized=yes; fi
    done
    [ "$personalized" = yes ] || fail 'Personalized restore ticket missing'
    [ "$("$payload/sha256" "$source")" = "$("$payload/sha256" "$ticket")" ] || fail 'Root restore manifest differs from staged source'
}
cache_access_ok() {
    sip0=$(printf '%s\n' "$1" | /usr/bin/sed -nE 's/^[[:space:]]*SIP Status:.*\(sip0\):[[:space:]]*([[:xdigit:]]+)[[:space:]]*$/\1/p')
    case "$sip0" in
        ''|*[!0123456789abcdefABCDEF]*) ;;
        *) if [ "${#sip0}" -le 16 ] && [ "$((0x$sip0 & 2))" -eq 2 ]; then return 0; fi ;;
    esac
    for directory in "$2" "$2/System" "$2/System/Library" "$2/System/Library/dyld"; do
        [ -d "$directory" ] && [ ! -L "$directory" ] || return 1
    done
    root_device=$(/usr/bin/stat -f '%d' "$2" 2>/dev/null) || return 1
    case "$root_device" in ''|*[!0-9]*) return 1 ;; esac
    for name in \
        dyld_shared_cache_arm64e \
        dyld_shared_cache_arm64e.01 \
        dyld_shared_cache_arm64e.02.dylddata \
        dyld_shared_cache_arm64e.03.dyldreadonly \
        dyld_shared_cache_arm64e.04.dyldlinkedit \
        dyld_shared_cache_arm64e.05 \
        dyld_shared_cache_arm64e.06.dylddata \
        dyld_shared_cache_arm64e.07.dyldreadonly \
        dyld_shared_cache_arm64e.08.dyldlinkedit \
        dyld_shared_cache_arm64e.09 \
        dyld_shared_cache_arm64e.10.dylddata \
        dyld_shared_cache_arm64e.11 \
        dyld_shared_cache_arm64e.12.dyldlinkedit; do
        file=$2/System/Library/dyld/$name
        [ -f "$file" ] && [ ! -L "$file" ] || return 1
        [ "$(/usr/bin/stat -f '%u' "$file" 2>/dev/null)" = 0 ] &&
        [ "$(/usr/bin/stat -f '%g' "$file" 2>/dev/null)" = 0 ] &&
        [ "$(/usr/bin/stat -f '%d' "$file" 2>/dev/null)" = "$root_device" ] || return 1
        flags=$(/usr/bin/stat -f '%f' "$file" 2>/dev/null) || return 1
        case "$flags" in ''|*[!0-9]*) return 1 ;; esac
        [ "$((flags & 524288))" -eq 524288 ] || return 1
    done
}
policy_ok() {
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'one true recoveryOS' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'OS Pairing Status[[:space:]]*:[[:space:]]*Paired([[:space:]]|$)' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*Security Mode:[[:space:]]*Permissive([[:space:]]+Security)?([[:space:]]*\(smb0[[:space:]]*&&[[:space:]]*smb1\):[[:space:]]*1)?[[:space:]]*$' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*CustomKC or fuOS Image4 Hash[[:space:]]+\(coih\):[[:space:]]*__ARCH_COIH__[[:space:]]*$'
}
post_policy_ok() {
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'one true recoveryOS' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi 'OS Pairing Status[[:space:]]*:[[:space:]]*Paired([[:space:]]|$)' &&
    printf '%s\n' "$1" | /usr/bin/grep -Eqi '^[[:space:]]*Security Mode:[[:space:]]*Permissive([[:space:]]+Security)?([[:space:]]*\(smb0[[:space:]]*&&[[:space:]]*smb1\):[[:space:]]*1)?[[:space:]]*$'
}
verify_pins
restore_ready
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not read exact test-group policy'
policy_ok "$policy" || fail 'Recovery pairing, Permissive mode, or current Arch coih changed'
cache_access_ok "$policy" "$system_mount" || fail 'Test System cache access is not ready'
printf '%s\n' 'DIAGNOSTIC ONLY: this temporarily selects a console/root marker kernel.' \
    'It does not boot Arch. Existing guarded install can restore the Arch candidate.' \
    'Type DIAG to configure the exact RDXNU-Test System volume.'
printf '%s' 'Confirmation: ' >&2
IFS= read -r answer </dev/tty || fail 'No interactive confirmation'
[ "$answer" = DIAG ] || fail 'Confirmation did not match'
verify_pins
restore_ready
policy=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not re-read exact test-group policy'
policy_ok "$policy" || fail 'Policy changed before diagnostic configure'
cache_access_ok "$policy" "$system_mount" || fail 'Test System cache access changed'
system_again=$(/usr/sbin/diskutil info -plist "$system_mount") || fail 'Test System mount disappeared'
[ "$(field "$system_again" VolumeUUID)" = '__SYSTEM__' ] || fail 'Test System mount identity changed'
[ "$(field "$system_again" APFSVolumeGroupID)" = '__GROUP__' ] || fail 'Test System group changed'
[ "$(field "$system_again" APFSContainerReference)" = "$container" ] || fail 'Test System container changed'
[ "$(field "$system_again" MountPoint)" = "$system_mount" ] || fail 'Test System mount path changed'
/usr/bin/kmutil configure-boot --compress --volume "$system_mount" --custom-boot-object "$payload/console-root-diagnostic.kc" || fail 'Diagnostic configure-boot failed'
after=$(/usr/bin/bputil -d -v '__GROUP__' 2>&1) || fail 'Could not verify changed test-group policy'
post_policy_ok "$after" || fail 'Recovery pairing or Permissive mode changed after configure'
new_coih=$(printf '%s\n' "$after" | /usr/bin/sed -nE 's/^[[:space:]]*CustomKC or fuOS Image4 Hash[[:space:]]+\(coih\):[[:space:]]*([[:xdigit:]]{96})[[:space:]]*$/\1/p')
case "$new_coih" in ''|*[!0123456789abcdefABCDEF]*) fail 'New custom boot hash missing or ambiguous' ;; esac
[ "${#new_coih}" -eq 96 ] || fail 'New custom boot hash is invalid or ambiguous'
new_coih_upper=$(printf '%s' "$new_coih" | /usr/bin/tr '[:lower:]' '[:upper:]')
[ "$new_coih_upper" != '__ARCH_COIH__' ] || fail 'Custom boot hash did not change'
verify_pins
printf 'RDXNU_DIAG configured=1 kernel_uuid=__UUID__ previous_coih=__ARCH_COIH__ new_coih=%s\n' "$new_coih"
printf '%s\n' 'RDXNU_DIAG diagnostic_only=1 arch_boot_proven=0' \
    'Run the existing guarded install in paired Recovery to restore the Arch candidate after this test.'
'''
    replacements = {
        '__MODEL__': volume.MODEL,
        '__GROUP__': volume.TEST_GROUP,
        '__SYSTEM__': volume.TEST_SYSTEM,
        '__CONTAINER__': volume.CONTAINER_UUID,
        '__BUILD__': volume.BUILD,
        '__PAYLOAD__': PAYLOAD,
        '__TOOL_SHA__': pins['sha256'],
        '__RECEIPT_SHA__': pins['receipt'],
        '__KC_SHA__': pins['console-root-diagnostic.kc'],
        '__LINK_SHA__': pins['console-root-diagnostic.json'],
        '__VERIFY_SHA__': pins['console-root-verification.json'],
        '__KERNEL_SHA__': pins['diagnostic-kernel.json'],
        '__UUID__': KERNEL_UUID,
        '__ARCH_COIH__': ARCH_COIH,
    }
    for marker, value in replacements.items():
        if marker not in script:
            raise ValueError(f'diagnostic command template changed: {marker}')
        script = script.replace(marker, value)
    return script.encode('ascii')


def target_check(data=DATA):
    """Read-only exact Mac, primary boot, APFS role, and target checks."""
    if Path(data) != DATA:
        raise ValueError('publication target is not the exact test Data mount')
    current = volume.container()
    info = volume.expected_volume(DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if (info.get('APFSContainerReference') != current.get('ContainerReference') or
            info.get('FileVault') is not False or
            info.get('WritableVolume') is not True or
            not info.get('GlobalPermissionsEnabled')):
        raise ValueError('test Data mount is not writable, unencrypted, owned APFS')
    system = volume.expected_volume(Path('/Volumes/RDXNU-Test'),
                                    volume.TEST_SYSTEM, volume.TEST_GROUP)
    if (system.get('FileVault') is not False or system.get('Sealed') != 'No' or
            system.get('Bootable') is not True):
        raise ValueError('test System state changed')
    if DATA.is_symlink() or not DATA.is_dir():
        raise ValueError('test Data mount is missing or unsafe')
    policy = subprocess.check_output(
        ['/usr/bin/bputil', '-d', '-v', volume.TEST_GROUP], text=True)
    coih = re.findall(r'(?im)^\s*CustomKC or fuOS Image4 Hash\s+\(coih\):\s*'
                      r'([0-9A-Fa-f]{96})\s*$', policy)
    if len(coih) != 1 or coih[0].upper() != ARCH_COIH:
        raise ValueError('test group does not select the pinned Arch custom kernel')
    return info


def _assert_data_root_fd(descriptor, *, require_secure=True):
    """Bind a directory FD to the currently mounted, recorded APFS Data root."""
    opened = os.fstat(descriptor)
    path_info = DATA.lstat()
    if (not stat.S_ISDIR(opened.st_mode) or
            (opened.st_dev, opened.st_ino) != (path_info.st_dev, path_info.st_ino) or
            not stat.S_ISDIR(path_info.st_mode)):
        raise ValueError('test Data mount changed while opening it')
    current = volume.container()
    info = volume.expected_volume(DATA, volume.TEST_GROUP, volume.TEST_GROUP)
    if info.get('APFSContainerReference') != current.get('ContainerReference'):
        raise ValueError('test Data container changed while opening it')
    opened_again = os.fstat(descriptor)
    path_again = DATA.lstat()
    if ((opened_again.st_dev, opened_again.st_ino) !=
            (path_again.st_dev, path_again.st_ino) or
            (opened.st_dev, opened.st_ino) !=
            (opened_again.st_dev, opened_again.st_ino)):
        raise ValueError('test Data mount changed during verification')
    acl_listing = subprocess.check_output(['/bin/ls', '-lde', str(DATA)], text=True)
    if not acl_listing or '+' in acl_listing.splitlines()[0].split()[0]:
        raise ValueError('test Data root has an unexpected access control list')
    ownership = (opened_again.st_uid, opened_again.st_gid,
                 stat.S_IMODE(opened_again.st_mode))
    if require_secure and ownership != TRUSTED_DATA_ROOT:
        raise ValueError('test Data root is not root-owned and non-writable')
    return ownership


def _open_data_root(*, require_secure=True):
    descriptor = os.open(DATA, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        _assert_data_root_fd(descriptor, require_secure=require_secure)
        return descriptor
    except Exception:
        os.close(descriptor)
        raise


def _secure_data_root():
    """Repair only the recorded writable mount-root owner and mode."""
    descriptor = _open_data_root(require_secure=False)
    try:
        ownership = _assert_data_root_fd(descriptor, require_secure=False)
        if ownership == TRUSTED_DATA_ROOT:
            return False
        if ownership != RECORDED_DATA_ROOT:
            raise ValueError('test Data root owner or mode is unexpected')
        # The test Data root was user-owned and group-writable. Restrict it
        # before transferring ownership so neither the command nor payload
        # can be replaced between staging and execution in Recovery.
        os.fchmod(descriptor, 0o700)
        os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, TRUSTED_DATA_ROOT[2])
        os.fsync(descriptor)
        _assert_data_root_fd(descriptor)
        return True
    finally:
        os.close(descriptor)


def payload_state(data, files, receipt_bytes):
    path = Path(data) / PAYLOAD
    try:
        metadata = path.lstat()
    except FileNotFoundError:
        return 'absent'
    if (not stat.S_ISDIR(metadata.st_mode) or metadata.st_uid != 0 or
            stat.S_IMODE(metadata.st_mode) != 0o755):
        return 'conflict'
    try:
        if {item.name for item in path.iterdir()} != set(FILES):
            return 'conflict'
        expected = dict(files)
        expected['payload-receipt.json'] = {
            'size': len(receipt_bytes), 'sha256': hashlib.sha256(receipt_bytes).hexdigest(),
            'mode': oct(FILES['payload-receipt.json'])}
        for name, item in expected.items():
            file = path / name
            info = file.lstat()
            if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or
                    stat.S_IMODE(info.st_mode) != FILES[name] or
                    info.st_size != item['size'] or digest(file) != item['sha256']):
                return 'conflict'
    except (OSError, ValueError):
        return 'conflict'
    return 'verified'


def command_state(data, expected):
    path = Path(data) / COMMAND
    try:
        info = path.lstat()
    except FileNotFoundError:
        return 'absent'
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or
            stat.S_IMODE(info.st_mode) != 0o755 or
            info.st_size != len(expected) or path.read_bytes() != expected):
        return 'conflict'
    return 'verified'


def inspect():
    sources, files, receipt_bytes = source_inventory()
    target_check()
    data_root_fd = _open_data_root(require_secure=False)
    try:
        data_root_ownership = _assert_data_root_fd(data_root_fd,
                                                    require_secure=False)
    finally:
        os.close(data_root_fd)
    if data_root_ownership not in (TRUSTED_DATA_ROOT, RECORDED_DATA_ROOT):
        raise ValueError('test Data root owner or mode is unexpected')
    expected = command_bytes(files, hashlib.sha256(receipt_bytes).hexdigest())
    return {
        'schema': 1,
        'action': 'publish separate console/root diagnostic only',
        'model': volume.MODEL,
        'kernel_uuid': KERNEL_UUID,
        'collection_sha256': COLLECTION_SHA256,
        'current_arch_coih': ARCH_COIH,
        'payload_directory': str(DATA / PAYLOAD),
        'payload_state': payload_state(DATA, files, receipt_bytes),
        'command': "sh '/Volumes/RDXNU-Test - Data/diag2'",
        'command_state': command_state(DATA, expected),
        'command_sha256': hashlib.sha256(expected).hexdigest(),
        'data_root_secure': data_root_ownership == TRUSTED_DATA_ROOT,
        'boot_configured': False,
        'startup_changed': False,
        'physical_boot_proven': False,
    }, sources, files, receipt_bytes, expected


def _exclusive_rename(parent_fd, source, target):
    function = ctypes.CDLL(None, use_errno=True).renameatx_np
    function.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
                         ctypes.c_char_p, ctypes.c_uint)
    function.restype = ctypes.c_int
    if function(parent_fd, os.fsencode(source), parent_fd, os.fsencode(target),
                RENAME_EXCL) != 0:
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), target)


def _copy_file(directory_fd, name, source, data, expected):
    descriptor = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                         0o600, dir_fd=directory_fd)
    source_fd = None
    try:
        if source is None:
            blocks = (data,)
        else:
            source_fd = os.open(source, os.O_RDONLY | os.O_NOFOLLOW)
            info = os.fstat(source_fd)
            if not stat.S_ISREG(info.st_mode) or info.st_size != expected['size']:
                raise ValueError(f'diagnostic source changed: {name}')
            blocks = iter(lambda: os.read(source_fd, BLOCK), b'')
        sha = hashlib.sha256()
        count = 0
        for block in blocks:
            sha.update(block)
            count += len(block)
            view = memoryview(block)
            while view:
                amount = os.write(descriptor, view)
                if amount <= 0:
                    raise OSError('short write while staging diagnostic payload')
                view = view[amount:]
        if count != expected['size'] or sha.hexdigest() != expected['sha256']:
            raise ValueError(f'diagnostic source changed while copying: {name}')
        os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, FILES[name])
        os.fsync(descriptor)
    finally:
        if source_fd is not None:
            os.close(source_fd)
        os.close(descriptor)


def _remove_own_directory(parent_fd, name, inode):
    try:
        info = os.stat(name, dir_fd=parent_fd, follow_symlinks=False)
    except FileNotFoundError:
        return
    if (info.st_dev, info.st_ino) != inode or not stat.S_ISDIR(info.st_mode):
        return
    directory_fd = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                           dir_fd=parent_fd)
    try:
        for child in os.listdir(directory_fd):
            if child not in FILES:
                raise ValueError('diagnostic staging directory gained an unexpected entry')
            os.unlink(child, dir_fd=directory_fd)
    finally:
        os.close(directory_fd)
    os.rmdir(name, dir_fd=parent_fd)
    os.fsync(parent_fd)


def _remove_own_command(parent_fd, inode):
    try:
        info = os.stat(COMMAND, dir_fd=parent_fd, follow_symlinks=False)
    except FileNotFoundError:
        return
    if (info.st_dev, info.st_ino) == inode and stat.S_ISREG(info.st_mode):
        os.unlink(COMMAND, dir_fd=parent_fd)
        os.fsync(parent_fd)


def _publish_payload(sources, files, receipt_bytes):
    parent_fd = _open_data_root()
    temp = TEMP_PREFIX + uuid.uuid4().hex
    temp_created = False
    published_inode = None
    try:
        os.mkdir(temp, 0o700, dir_fd=parent_fd)
        temp_created = True
        directory_fd = os.open(temp, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW,
                               dir_fd=parent_fd)
        try:
            for name, path in sources.items():
                _copy_file(directory_fd, name, path, None, files[name])
            receipt_info = {'size': len(receipt_bytes),
                            'sha256': hashlib.sha256(receipt_bytes).hexdigest()}
            _copy_file(directory_fd, 'payload-receipt.json', None, receipt_bytes,
                       receipt_info)
            os.fchown(directory_fd, 0, 0)
            os.fchmod(directory_fd, 0o755)
            os.fsync(directory_fd)
            info = os.fstat(directory_fd)
            published_inode = (info.st_dev, info.st_ino)
        finally:
            os.close(directory_fd)
        _assert_data_root_fd(parent_fd)
        _exclusive_rename(parent_fd, temp, PAYLOAD)
        temp_created = False
        os.fsync(parent_fd)
        if payload_state(DATA, files, receipt_bytes) != 'verified':
            raise ValueError('published diagnostic payload failed verification')
        return published_inode
    except Exception:
        if published_inode is not None and not temp_created:
            _remove_own_directory(parent_fd, PAYLOAD, published_inode)
        raise
    finally:
        if temp_created:
            try:
                info = os.stat(temp, dir_fd=parent_fd, follow_symlinks=False)
                _remove_own_directory(parent_fd, temp, (info.st_dev, info.st_ino))
            except FileNotFoundError:
                pass
        os.close(parent_fd)


def _publish_command(expected):
    parent_fd = _open_data_root()
    temp = COMMAND_TEMP_PREFIX + uuid.uuid4().hex
    descriptor = None
    created = None
    verified = False
    try:
        descriptor = os.open(temp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                             0o600, dir_fd=parent_fd)
        view = memoryview(expected)
        while view:
            amount = os.write(descriptor, view)
            if amount <= 0:
                raise OSError('short write while staging diagnostic command')
            view = view[amount:]
        os.fchown(descriptor, 0, 0)
        os.fchmod(descriptor, 0o755)
        os.fsync(descriptor)
        info = os.fstat(descriptor)
        created = (info.st_dev, info.st_ino)
        os.close(descriptor)
        descriptor = None
        _assert_data_root_fd(parent_fd)
        os.link(temp, COMMAND, src_dir_fd=parent_fd, dst_dir_fd=parent_fd,
                follow_symlinks=False)
        os.fsync(parent_fd)
        if command_state(DATA, expected) != 'verified':
            raise ValueError('published diagnostic command failed verification')
        verified = True
        return created
    finally:
        if descriptor is not None:
            os.close(descriptor)
        if not verified and created is not None:
            try:
                info = os.stat(COMMAND, dir_fd=parent_fd, follow_symlinks=False)
                if (info.st_dev, info.st_ino) == created:
                    os.unlink(COMMAND, dir_fd=parent_fd)
                    os.fsync(parent_fd)
            except FileNotFoundError:
                pass
        try:
            os.unlink(temp, dir_fd=parent_fd)
        except FileNotFoundError:
            pass
        os.close(parent_fd)


def publish():
    if os.geteuid() != 0:
        raise PermissionError('diagnostic publication requires root')
    plan, sources, files, receipt_bytes, expected = inspect()
    if plan['payload_state'] == 'conflict' or plan['command_state'] == 'conflict':
        raise ValueError('unexpected diagnostic payload or command exists')
    if plan['payload_state'] == 'absent' and plan['command_state'] != 'absent':
        raise ValueError('diagnostic command exists without its payload')
    root_secured = _secure_data_root()
    # Once the parent is root-owned, recheck that it is still the exact test
    # APFS mount, with the original Arch object selected, before any copy.
    plan = inspect()[0]
    if (not plan['data_root_secure'] or
            plan['payload_state'] == 'conflict' or
            plan['command_state'] == 'conflict'):
        raise ValueError('diagnostic target changed after securing Data root')
    created_payload = None
    created_command = None
    try:
        if plan['payload_state'] == 'absent':
            created_payload = _publish_payload(sources, files, receipt_bytes)
        if plan['command_state'] == 'absent':
            created_command = _publish_command(expected)
        result = inspect()[0]
        if result['payload_state'] != 'verified' or result['command_state'] != 'verified':
            raise ValueError('diagnostic publication prerequisites changed')
        return dict(result, publication_state='published' if (
            created_payload or created_command) else 'verified',
                    data_root_secured_now=root_secured)
    except Exception:
        if created_payload is not None or created_command is not None:
            parent_fd = _open_data_root()
            try:
                if created_command is not None:
                    _remove_own_command(parent_fd, created_command)
                if created_payload is not None:
                    _remove_own_directory(parent_fd, PAYLOAD, created_payload)
            finally:
                os.close(parent_fd)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--publish', action='store_true',
                        help='root-only exclusive publication on exact test Data')
    args = parser.parse_args()
    try:
        result = publish() if args.publish else inspect()[0]
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'RDXNU console/root diagnostic staging failed: {error}\n')


if __name__ == '__main__':
    main()
