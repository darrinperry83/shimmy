#!/usr/bin/env python3
"""Independently verify the offline clean T6020 XNU control fileset."""

import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

import build_clean_t6020_control as build
import link_clean_t6020_control as link

sys.path.insert(0, str(build.PROJECT))
from make_collection_checkpoint import sections
from stock_collection import fileset_entries, image_uuid, load_commands

VERIFICATION = build.WORK / 'clean-t6020-verification.json'


def digest(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def collection_entry(data):
    threads = [(offset, size) for cmd, offset, size in load_commands(data) if cmd == 5]
    if len(threads) != 1 or threads[0][1] != 288:
        raise ValueError('expected one ARM64 LC_UNIXTHREAD boot entry')
    thread = threads[0][0]
    if struct.unpack_from('<II', data, thread + 8) != (6, 68):
        raise ValueError('unexpected ARM64 thread state')
    pc = struct.unpack_from('<Q', data, thread + 272)[0]
    segments = []
    for cmd, offset, _ in load_commands(data):
        if cmd == 0x19 and data[offset + 8:offset + 24].rstrip(b'\0') == b'__TEXT_BOOT_EXEC':
            vmaddr, mapped, file_offset, file_size = struct.unpack_from('<4Q', data, offset + 24)
            initprot = struct.unpack_from('<I', data, offset + 60)[0]
            segments.append((vmaddr, mapped, file_offset, file_size, initprot))
    if len(segments) != 1:
        raise ValueError('expected one boot executable segment')
    vmaddr, mapped, file_offset, file_size, initprot = segments[0]
    if (not initprot & 4 or pc < vmaddr or pc + 4 > vmaddr + mapped
            or pc + 4 > vmaddr + file_size or file_offset + file_size > len(data)):
        raise ValueError('collection entry is not mapped and file-backed executable code')
    position = file_offset + pc - vmaddr
    if struct.unpack_from('<I', data, position)[0] == 0:
        raise ValueError('collection entry begins with a zero instruction')
    kernel_offsets = []
    for cmd, offset, size in load_commands(data):
        if cmd != 0x80000035:
            continue
        name_offset = struct.unpack_from('<I', data, offset + 24)[0]
        name = data[offset + name_offset:offset + size].split(b'\0', 1)[0]
        if name == b'com.apple.kernel':
            kernel_offsets.append(struct.unpack_from('<Q', data, offset + 16)[0])
    if len(kernel_offsets) != 1:
        raise ValueError('expected one embedded kernel header')
    boot_sections = [item for item in sections(data, kernel_offsets[0])
                     if item[:2] == ('__TEXT_BOOT_EXEC', '__bootcode') and item[5]]
    if (len(boot_sections) != 1 or not boot_sections[0][2] <= pc <
            boot_sections[0][2] + boot_sections[0][3]):
        raise ValueError('collection entry is outside embedded kernel bootcode')
    return {'pc': hex(pc), 'file_offset': position,
            'instruction': hex(struct.unpack_from('<I', data, position)[0]),
            'bootcode_address': hex(boot_sections[0][2]),
            'bootcode_size': boot_sections[0][3]}


def main():
    source_receipt = json.loads(build.RECEIPT.read_text())
    link_receipt = json.loads(link.RECEIPT.read_text())
    stock_receipt = json.loads(link.STOCK_RECEIPT.read_text())
    build_report_path = (build.TARGET / 'build-result.json').resolve()
    kernel = (build.TARGET / 'obj/DEVELOPMENT_ARM64_T6020/kernel.development.t6020').resolve()
    collection = link.COLLECTION.resolve()
    if (source_receipt.get('state') != 'compiled-offline'
            or source_receipt.get('source_commit') != build.PINNED_SOURCE_COMMIT
            or source_receipt.get('pinned_source_support_sha256') != build.source_snapshot()
            or source_receipt.get('build_report') != str(build_report_path)
            or source_receipt.get('build_report_sha256') != digest(build_report_path)
            or source_receipt.get('kernel') != str(kernel)
            or source_receipt.get('kernel_sha256') != digest(kernel)
            or source_receipt.get('svc_elf_arch_init_overlays') is not False
            or source_receipt.get('startup_entry_mode') != 'stock'
            or source_receipt.get('physical_boot_observed') is not False
            or source_receipt.get('installed') is not False):
        raise ValueError('clean source receipt, source snapshot, or kernel changed')
    build_report = json.loads(build_report_path.read_text())
    if build.check_build(build_report) != kernel:
        raise ValueError('clean source build no longer verifies')
    if struct.unpack_from('<4I', kernel.read_bytes()) != (
            0xfeedfacf, 0x0100000c, 0xc0000002, 0x2):
        raise ValueError('source kernel is not an arm64e Mach-O executable')
    found = re.findall(r'UUID: ([A-F0-9-]{36}) \(arm64e\)',
                       subprocess.check_output(['/usr/bin/xcrun', 'dwarfdump', '--uuid',
                                                str(kernel)], text=True))
    if len(found) != 1 or found[0] != link_receipt.get('kernel_uuid'):
        raise ValueError('source-built kernel UUID changed')
    if (link_receipt.get('state') != 'linked-offline'
            or link_receipt.get('model') != 'Mac14,5'
            or link_receipt.get('board') != 'j414cap'
            or link_receipt.get('machine') != 'T6020'
            or link_receipt.get('build') != '25F80'
            or link_receipt.get('configuration') != 'DEVELOPMENT'
            or link_receipt.get('startup_entry_mode') != 'stock'
            or link_receipt.get('source_receipt') != str(build.RECEIPT)
            or link_receipt.get('source_receipt_sha256') != digest(build.RECEIPT)
            or link_receipt.get('kernel') != str(kernel)
            or link_receipt.get('kernel_sha256') != digest(kernel)
            or link_receipt.get('collection') != str(collection)
            or link_receipt.get('collection_sha256') != digest(collection)
            or link_receipt.get('link_command') != str(build.WORK / 'clean-link-command.json')
            or link_receipt.get('link_command_sha256') !=
                digest(build.WORK / 'clean-link-command.json')
            or link_receipt.get('stock_receipt') != str(link.STOCK_RECEIPT)
            or link_receipt.get('stock_receipt_sha256') != digest(link.STOCK_RECEIPT)
            or link_receipt.get('physical_boot_observed') is not False
            or link_receipt.get('installed') is not False):
        raise ValueError('clean linked receipt or artifact changed')
    command = json.loads((build.WORK / 'clean-link-command.json').read_text())
    _, _, roots = link.verify_stock()
    selected = [command[index + 1] for index, value in enumerate(command[:-1])
                if value == '--bundle-identifier']
    if (not isinstance(command, list) or selected != roots
            or command[:2] != ['kmutil', 'create']
            or '--explicit-only' not in command
            or command[command.index('--kernel') + 1] != str(kernel)
            or command[command.index('--boot-path') + 1] != str(collection)
            or command[command.index('--build') + 1] != '25F80'):
        raise ValueError('link command differs from pinned stock-driver build')
    stock_kc = Path(stock_receipt['extracted'])
    if (stock_receipt.get('product_build') != '25F80'
            or stock_receipt.get('board') != 'j414cap'
            or stock_receipt.get('extracted_sha256') != digest(stock_kc)
            or stock_receipt.get('extracted_sha256') != link_receipt['stock_collection_sha256']):
        raise ValueError('stock collection changed')
    stock_entries = fileset_entries(stock_kc.read_bytes())
    linked_data = collection.read_bytes()
    linked_entries = fileset_entries(linked_data)
    stock = {item['identifier']: item['uuid'] for item in stock_entries}
    linked = {item['identifier']: item['uuid'] for item in linked_entries}
    if (stock_entries != stock_receipt['entries']
            or len(linked_entries) != 357 or len(linked) != 357
            or set(linked) != set(stock)
            or linked.get('com.apple.kernel') != found[0]
            or image_uuid(linked_data, 0) is None
            or any(linked[key] != uuid for key, uuid in stock.items()
                   if key != 'com.apple.kernel')):
        raise ValueError('embedded kernel or stock driver set/UUIDs changed')
    entry = collection_entry(linked_data)
    inspection = subprocess.run(['kmutil', 'inspect', '--boot-path', str(collection),
                                 '--no-variant-extension', '--no-header'],
                                capture_output=True, text=True)
    if inspection.returncode:
        raise ValueError(f'kmutil inspect rejected clean collection ({inspection.returncode})')
    result = {'schema': 1, 'verified': True, 'model': 'Mac14,5', 'board': 'j414cap',
              'machine': 'T6020', 'build': '25F80', 'configuration': 'DEVELOPMENT',
              'startup_entry_mode': 'stock', 'kernel_sha256': digest(kernel),
              'kernel_uuid': found[0], 'collection_sha256': digest(collection),
              'collection_uuid': image_uuid(linked_data, 0),
              'entry': entry, 'fileset_entries': len(linked_entries),
              'stock_driver_uuids_unchanged': True,
              'pinned_source_snapshot_verified': True,
              'no_svc_elf_arch_init_overlays': True,
              'kmutil_inspect_passed': True,
              'physical_boot_observed': False, 'installed': False}
    VERIFICATION.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
