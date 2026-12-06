#!/usr/bin/env python3
"""Link and independently inspect the isolated console/root diagnostic KC."""

import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

import build_diagnostic as build
import diagnostic_overlay

sys.path.insert(0, str(build.PROJECT))
import stock_collection

WORK = build.WORK
HOST = build.OUT / 'host-builds/25F80/Mac14,5-j414cap-t6020'
STOCK_RECEIPT = HOST / 'driver-check/stock-collection.json'
CONTROL_RECEIPT = HOST / 'full-stock-link-receipt.json'
COLLECTION = WORK / 'console-root-diagnostic.kc'
RECEIPT = WORK / 'console-root-diagnostic.json'


def digest(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def kernel_uuid(path):
    result = subprocess.check_output(['/usr/bin/xcrun', 'dwarfdump', '--uuid', str(path)],
                                     text=True)
    found = re.findall(r'UUID: ([A-F0-9-]{36}) \(arm64e\)', result)
    if len(found) != 1:
        raise ValueError('expected exactly one arm64e kernel UUID')
    return found[0]


def verify_compiled():
    report = json.loads((WORK / 'diagnostic-kernel.json').read_text())
    build_report = json.loads(Path(report['build_report']).read_text())
    kernel = Path(report['kernel']).resolve()
    if (not kernel.is_relative_to(build.TARGET.resolve()) or
            report.get('state') != 'compiled-offline' or
            build_report.get('state') != 'built' or
            build_report.get('returncode') != 0 or
            build_report.get('source_restored') is not True or
            build_report.get('physical_boot_experiment') is not True or
            build_report.get('machine') != 'T6020' or
            build_report.get('kernel_sha256') != digest(kernel) or
            report.get('kernel_sha256') != digest(kernel)):
        raise ValueError('separate physical diagnostic kernel build does not verify')
    data = kernel.read_bytes()
    for marker in (diagnostic_overlay.CONSOLE_MARKER,
                   diagnostic_overlay.PRE_ROOT_MARKER,
                   diagnostic_overlay.POST_ROOT_MARKER):
        if data.count(marker.encode()) != 1:
            raise ValueError(f'kernel does not contain one unique marker: {marker}')
    if not report['diagnostic_overlay']['text_mode_requested'] or (
            report['diagnostic_overlay']['boot_argument_required']):
        raise ValueError('diagnostic marker is not unconditional text mode')
    return report, kernel, kernel_uuid(kernel)


def verify_stock():
    stock = json.loads(STOCK_RECEIPT.read_text())
    control = json.loads(CONTROL_RECEIPT.read_text())
    extracted = Path(stock['extracted'])
    if (stock.get('product_build') != '25F80' or stock.get('board') != 'j414cap' or
            stock.get('extracted_sha256') != digest(extracted) or
            stock.get('loaded_ids_absent_from_boot_collection') or
            stock.get('loaded_uuid_mismatches') or
            control.get('target', {}).get('model') != 'Mac14,5' or
            control.get('target', {}).get('machine') != 'T6020'):
        raise ValueError('pinned stock Mac14,5 driver inventory does not verify')
    entries = stock_collection.fileset_entries(extracted.read_bytes())
    if entries != stock['entries']:
        raise ValueError('stock fileset changed since inventory')
    roots = sorted(item['identifier'] for item in entries
                   if item['identifier'] != 'com.apple.kernel' and
                   not item['identifier'].startswith('com.apple.kpi.'))
    if roots != control.get('explicit_bundle_identifiers'):
        raise ValueError('KDK root identifiers differ from verified stock link')
    return stock, entries, roots


def main():
    if COLLECTION.exists() or RECEIPT.exists():
        raise ValueError('diagnostic collection/receipt already exists; refusing overwrite')
    report, kernel, uuid = verify_compiled()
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
    (WORK / 'console-root-link-command.json').write_text(json.dumps(command, indent=2) + '\n')
    with (WORK / 'console-root-link.log').open('w') as stream:
        completed = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT)
    if completed.returncode:
        raise RuntimeError(f'kmutil create failed ({completed.returncode}); see console-root-link.log')
    entries = stock_collection.fileset_entries(COLLECTION.read_bytes())
    stock_by_id = {item['identifier']: item['uuid'] for item in stock_entries}
    actual_by_id = {item['identifier']: item['uuid'] for item in entries}
    if (len(actual_by_id) != len(entries) or
            set(actual_by_id) != set(stock_by_id) or
            actual_by_id.get('com.apple.kernel') != uuid or
            any(actual_by_id[key] != value for key, value in stock_by_id.items()
                if key != 'com.apple.kernel')):
        raise ValueError('diagnostic KC differs from pinned stock driver IDs/UUIDs')
    inspection = subprocess.run(['kmutil', 'inspect', '--boot-path', str(COLLECTION),
                                 '--no-variant-extension', '--no-header'],
                                text=True, capture_output=True)
    (WORK / 'console-root-inspection.txt').write_text(inspection.stdout + inspection.stderr)
    if inspection.returncode:
        raise ValueError(f'kmutil inspect rejected diagnostic KC ({inspection.returncode})')
    result = {'schema': 1, 'state': 'linked-offline', 'model': 'Mac14,5',
              'board': 'j414cap', 'machine': 'T6020', 'build': '25F80',
              'kernel': str(kernel), 'kernel_sha256': digest(kernel), 'kernel_uuid': uuid,
              'source_receipt': str(WORK / 'diagnostic-kernel.json'),
              'source_receipt_sha256': digest(WORK / 'diagnostic-kernel.json'),
              'stock_receipt': str(STOCK_RECEIPT),
              'stock_collection_sha256': stock['extracted_sha256'],
              'collection': str(COLLECTION), 'collection_sha256': digest(COLLECTION),
              'entries': len(entries), 'stock_driver_uuid_count': len(entries) - 1,
              'exact_stock_ids': True, 'unchanged_stock_driver_uuids': True,
              'kmutil_inspect_passed': True, 'diagnostic_markers': [
                  diagnostic_overlay.CONSOLE_MARKER,
                  diagnostic_overlay.PRE_ROOT_MARKER,
                  diagnostic_overlay.POST_ROOT_MARKER],
              'physical_boot_observed': False, 'installed': False}
    RECEIPT.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
