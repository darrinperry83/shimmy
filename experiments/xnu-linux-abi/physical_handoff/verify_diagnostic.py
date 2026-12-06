#!/usr/bin/env python3
"""Independently verify the offline Mac14,5 console/root diagnostic KC."""

import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent
OUT = PROJECT / 'out'
WORK = OUT / 'physical-handoff/console-root-diagnostic'
HOST = OUT / 'host-builds/25F80/Mac14,5-j414cap-t6020'
sys.path.insert(0, str(PROJECT))
import stock_collection

MARKERS = ('RDXNU DIAG C1 console initialized',
           'RDXNU DIAG M1 pre-root mount',
           'RDXNU DIAG M2 root mounted')


def sha256(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def main():
    link_receipt = json.loads((WORK / 'console-root-diagnostic.json').read_text())
    source_receipt = json.loads((WORK / 'diagnostic-kernel.json').read_text())
    stock_receipt = json.loads((HOST / 'driver-check/stock-collection.json').read_text())
    build_report = json.loads(Path(source_receipt['build_report']).read_text())
    kernel = Path(link_receipt['kernel']).resolve()
    collection = Path(link_receipt['collection']).resolve()
    if (not kernel.is_relative_to(WORK.resolve()) or
            collection != (WORK / 'console-root-diagnostic.kc').resolve() or
            link_receipt.get('state') != 'linked-offline' or
            source_receipt.get('state') != 'compiled-offline' or
            link_receipt.get('model') != 'Mac14,5' or
            link_receipt.get('board') != 'j414cap' or
            link_receipt.get('machine') != 'T6020' or
            link_receipt.get('build') != '25F80' or
            link_receipt.get('installed') is not False or
            link_receipt.get('physical_boot_observed') is not False):
        raise ValueError('diagnostic receipt is not an uninstalled Mac14,5 offline artifact')
    if (sha256(kernel) != link_receipt['kernel_sha256'] or
            sha256(kernel) != source_receipt['kernel_sha256'] or
            sha256(collection) != link_receipt['collection_sha256'] or
            sha256(WORK / 'diagnostic-kernel.json') != link_receipt['source_receipt_sha256']):
        raise ValueError('kernel, collection or source receipt digest changed')
    uuid_output = subprocess.check_output(['/usr/bin/xcrun', 'dwarfdump', '--uuid',
                                           str(kernel)], text=True)
    found = re.findall(r'UUID: ([A-F0-9-]{36}) \(arm64e\)', uuid_output)
    if len(found) != 1 or found[0] != link_receipt['kernel_uuid']:
        raise ValueError('diagnostic kernel UUID changed')
    kernel_data = kernel.read_bytes()
    if any(kernel_data.count(marker.encode()) != 1 for marker in MARKERS):
        raise ValueError('kernel markers are absent or duplicated')
    if (build_report.get('state') != 'built' or build_report.get('returncode') != 0 or
            build_report.get('source_restored') is not True or
            build_report.get('physical_boot_experiment') is not True or
            build_report.get('machine') != 'T6020' or
            build_report.get('kernel_sha256') != sha256(kernel)):
        raise ValueError('isolated source build report no longer verifies')
    markers = source_receipt['diagnostic_overlay']['markers']
    for relative in ('osfmk/arm64/sptm/arm_init_sptm.c', 'bsd/kern/bsd_init.c'):
        if (build_report['elf_source_sha256'].get(relative) !=
                markers[relative]['overlay_sha256'] or
                sha256(WORK / 'source' / relative) != markers[relative]['base_sha256']):
            raise ValueError(f'isolated XNU source/overlay hash changed: {relative}')
    if (source_receipt['diagnostic_overlay'].get('boot_argument_required') is not False or
            source_receipt['diagnostic_overlay'].get('text_mode_requested') is not True):
        raise ValueError('markers are not unconditional text mode')
    stock_kc = Path(stock_receipt['extracted'])
    if (stock_receipt.get('product_build') != '25F80' or
            stock_receipt.get('board') != 'j414cap' or
            sha256(stock_kc) != stock_receipt['extracted_sha256'] or
            stock_receipt['extracted_sha256'] != link_receipt['stock_collection_sha256']):
        raise ValueError('stock KC receipt changed')
    stock_entries = stock_collection.fileset_entries(stock_kc.read_bytes())
    custom_entries = stock_collection.fileset_entries(collection.read_bytes())
    stock = {item['identifier']: item['uuid'] for item in stock_entries}
    custom = {item['identifier']: item['uuid'] for item in custom_entries}
    if (len(stock) != len(stock_entries) or len(custom) != len(custom_entries) or
            set(stock) != set(custom) or
            custom.get('com.apple.kernel') != found[0] or
            any(custom[key] != uuid for key, uuid in stock.items()
                if key != 'com.apple.kernel') or
            len(custom_entries) != link_receipt['entries']):
        raise ValueError('fileset kernel or stock driver UUIDs differ')
    inspected = subprocess.run(['kmutil', 'inspect', '--boot-path', str(collection),
                                '--no-variant-extension', '--no-header'],
                               capture_output=True, text=True)
    if inspected.returncode:
        raise ValueError('kmutil inspect rejected diagnostic KC')
    result = {'schema': 1, 'verified': True, 'kernel_sha256': sha256(kernel),
              'kernel_uuid': found[0], 'collection_sha256': sha256(collection),
              'fileset_entries': len(custom_entries),
              'unchanged_stock_driver_uuids': True,
              'all_three_markers_in_kernel': True,
              'text_mode_requested': True,
              'isolated_source_restored': True,
              'kmutil_inspect_passed': True,
              'physical_boot_observed': False, 'installed': False}
    (WORK / 'console-root-verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
