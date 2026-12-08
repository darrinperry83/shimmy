#!/usr/bin/env python3
"""Link the clean source-built T6020 kernel with pinned stock 25F80 drivers.

The output is an offline fileset under out/physical-handoff only. No startup
volume, boot object, or security policy is changed.
"""

import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

import build_clean_t6020_control as build

sys.path.insert(0, str(build.PROJECT))
import stock_collection

HOST = build.OUT / 'host-builds/25F80/Mac14,5-j414cap-t6020'
STOCK_RECEIPT = HOST / 'driver-check/stock-collection.json'
CONTROL_RECEIPT = HOST / 'full-stock-link-receipt.json'
COLLECTION = build.WORK / 'clean-t6020-control.kc'
RECEIPT = build.WORK / 'clean-t6020-control.json'


def digest(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def kernel_uuid(path):
    output = subprocess.check_output(['/usr/bin/xcrun', 'dwarfdump', '--uuid',
                                      str(path)], text=True)
    uuids = re.findall(r'UUID: ([A-F0-9-]{36}) \(arm64e\)', output)
    if len(uuids) != 1:
        raise ValueError('expected exactly one arm64e kernel UUID')
    return uuids[0]


def verify_compiled():
    source_receipt = json.loads(build.RECEIPT.read_text())
    build_report_path = Path(source_receipt['build_report']).resolve()
    if (build_report_path != (build.TARGET / 'build-result.json').resolve()
            or source_receipt.get('state') != 'compiled-offline'
            or source_receipt.get('source_commit') != build.PINNED_SOURCE_COMMIT
            or source_receipt.get('svc_elf_arch_init_overlays') is not False
            or source_receipt.get('startup_entry_mode') != 'stock'
            or source_receipt.get('physical_boot_observed') is not False
            or source_receipt.get('installed') is not False
            or source_receipt.get('build_report_sha256') != digest(build_report_path)):
        raise ValueError('clean source build receipt does not verify')
    report = json.loads(build_report_path.read_text())
    kernel = build.check_build(report)
    if source_receipt['kernel_sha256'] != digest(kernel):
        raise ValueError('clean source kernel digest differs from receipt')
    return source_receipt, kernel, kernel_uuid(kernel)


def verify_stock():
    stock = json.loads(STOCK_RECEIPT.read_text())
    control = json.loads(CONTROL_RECEIPT.read_text())
    extracted = Path(stock['extracted'])
    if (stock.get('product_build') != '25F80' or stock.get('board') != 'j414cap'
            or stock.get('extracted_sha256') != digest(extracted)
            or stock.get('loaded_ids_absent_from_boot_collection')
            or stock.get('loaded_uuid_mismatches')
            or control.get('target', {}).get('model') != 'Mac14,5'
            or control.get('target', {}).get('machine') != 'T6020'):
        raise ValueError('pinned Mac14,5 stock driver inventory does not verify')
    entries = stock_collection.fileset_entries(extracted.read_bytes())
    if entries != stock['entries'] or len(entries) != 357:
        raise ValueError('stock 25F80 fileset changed since inventory')
    roots = sorted(item['identifier'] for item in entries
                   if item['identifier'] != 'com.apple.kernel'
                   and not item['identifier'].startswith('com.apple.kpi.'))
    if roots != control.get('explicit_bundle_identifiers'):
        raise ValueError('KDK driver roots differ from pinned stock link')
    return stock, entries, roots


def main():
    if COLLECTION.exists() or RECEIPT.exists():
        raise ValueError('clean control collection/receipt already exists; refusing overwrite')
    source_receipt, kernel, uuid = verify_compiled()
    stock, stock_entries, roots = verify_stock()
    kdk = build.OUT / 'KDK_26.5.1_25F80.kdk'
    repository = kdk / 'System/Library/Extensions'
    if not repository.is_dir():
        raise ValueError('pinned KDK driver repository is absent')
    command = ['kmutil', 'create', '--arch', 'arm64e', '--variant-suffix', 'release',
               '--new', 'boot', '--strip', 'none', '--kernel', str(kernel),
               '--boot-path', str(COLLECTION), '--no-variant-extension',
               '--repository', str(repository), '--volume-root', '/', '--kdk', str(kdk),
               '--build', '25F80', '--explicit-only']
    for identifier in roots:
        command += ['--bundle-identifier', identifier]
    command_path = build.WORK / 'clean-link-command.json'
    command_path.write_text(json.dumps(command, indent=2) + '\n')
    log = build.WORK / 'clean-link.log'
    with log.open('w') as stream:
        completed = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT)
    if completed.returncode:
        raise RuntimeError(f'kmutil create failed ({completed.returncode}); see {log}')
    actual = stock_collection.fileset_entries(COLLECTION.read_bytes())
    original_by_id = {item['identifier']: item['uuid'] for item in stock_entries}
    actual_by_id = {item['identifier']: item['uuid'] for item in actual}
    if (len(actual_by_id) != len(actual)
            or set(actual_by_id) != set(original_by_id)
            or actual_by_id.get('com.apple.kernel') != uuid
            or any(actual_by_id[key] != value for key, value in original_by_id.items()
                   if key != 'com.apple.kernel')):
        raise ValueError('clean KC differs from pinned stock driver IDs/UUIDs')
    inspection = subprocess.run(['kmutil', 'inspect', '--boot-path', str(COLLECTION),
                                 '--no-variant-extension', '--no-header'],
                                text=True, capture_output=True)
    (build.WORK / 'clean-inspection.txt').write_text(inspection.stdout + inspection.stderr)
    if inspection.returncode:
        raise ValueError(f'kmutil inspect rejected clean KC ({inspection.returncode})')
    receipt = {'schema': 1, 'state': 'linked-offline', 'model': 'Mac14,5',
               'board': 'j414cap', 'machine': 'T6020', 'build': '25F80',
               'configuration': 'DEVELOPMENT', 'startup_entry_mode': 'stock',
               'kernel': str(kernel), 'kernel_sha256': digest(kernel),
               'kernel_uuid': uuid, 'source_receipt': str(build.RECEIPT),
               'source_receipt_sha256': digest(build.RECEIPT),
               'stock_receipt': str(STOCK_RECEIPT),
               'stock_receipt_sha256': digest(STOCK_RECEIPT),
               'stock_collection_sha256': stock['extracted_sha256'],
               'collection': str(COLLECTION), 'collection_sha256': digest(COLLECTION),
               'link_command': str(command_path), 'link_command_sha256': digest(command_path),
               'entries': len(actual), 'stock_driver_uuid_count': len(actual) - 1,
               'exact_stock_ids': True, 'unchanged_stock_driver_uuids': True,
               'kmutil_inspect_passed': True, 'svc_elf_arch_init_overlays': False,
               'physical_boot_observed': False, 'installed': False}
    RECEIPT.write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps(receipt, indent=2))


if __name__ == '__main__':
    main()
