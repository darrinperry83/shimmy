#!/usr/bin/env python3
"""Plan or link an offline stock-driver KC for this physical Mac.

The default action only reads and verifies the host and its compiled Linux
personality. --link inventories the active stock boot KC and uses the pinned
local KDK to build a new collection under out/host-builds/. Neither action
installs a boot object, changes boot policy, or reboots the Mac.
"""

import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import uuid

import build_for_mac
import stock_collection
import stock_inventory


OUT = Path(__file__).resolve().parent / 'out'
UUID_PATTERN = re.compile(r'UUID: ([A-F0-9-]{36}) \(arm64e\)')


def host_directory(target):
    return OUT / 'host-builds' / target['build'] / (
        target['model'] + '-' + target['board'] + '-' + target['machine'].lower())


def read_json(path):
    value = json.loads(path.read_text())
    if not isinstance(value, dict):
        raise ValueError(f'expected a JSON object in {path}')
    return value


def atomic_json(path, value):
    temporary = path.with_name('.' + path.name + '-' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('x') as stream:
            json.dump(value, stream, indent=2)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def only_arm64e_uuid(output):
    found = UUID_PATTERN.findall(output)
    if len(found) != 1:
        raise ValueError('expected exactly one arm64e kernel UUID')
    return str(uuid.UUID(found[0])).upper()


def verify_personality(receipt, inspected):
    target = inspected['target']
    if (receipt.get('schema') != 1 or receipt.get('state') != 'compiled' or
            receipt.get('profile') != 'linux-personality' or
            receipt.get('target') != target or
            receipt.get('pinned_release') != inspected['pinned_release'] or
            receipt.get('sdk_version') != inspected['sdk_version'] or
            receipt.get('source') != inspected['source'] or
            receipt.get('kdk') != inspected['kdk'] or
            receipt.get('physical_init_selection') is not True):
        raise ValueError('Linux personality receipt is not bound to the current pinned physical Mac')
    if inspected['source']['state'] != 'verified' or inspected['kdk']['state'] != 'verified':
        raise ValueError('pinned source and local KDK must both verify before linking')
    details = receipt.get('kernel', {})
    kernel = Path(details.get('path', '')).resolve()
    expected_root = (OUT / target['machine'].lower()).resolve()
    if (details.get('architecture') != 'arm64e' or
            kernel.name != 'kernel.development.' + target['machine'].lower() or
            not kernel.is_relative_to(expected_root) or not kernel.is_file()):
        raise ValueError('Linux personality kernel is not the expected machine artifact')
    if details.get('sha256') != build_for_mac.digest(kernel):
        raise ValueError('Linux personality kernel SHA-256 changed after compilation')
    uuid_output = subprocess.check_output(
        ['/usr/bin/xcrun', 'dwarfdump', '--uuid', str(kernel)], text=True)
    actual_uuid = only_arm64e_uuid(uuid_output)
    if details.get('uuid') != actual_uuid:
        raise ValueError('Linux personality kernel UUID changed after compilation')
    report_path = Path(receipt.get('build_report', '')).resolve()
    if report_path != kernel.parents[2] / 'build-result.json' or not report_path.is_file():
        raise ValueError('Linux personality build report is missing or outside its build directory')
    report = read_json(report_path)
    if (report.get('state') != 'built' or report.get('returncode') != 0 or
            report.get('machine') != target['machine'] or
            report.get('kernel') != str(kernel) or
            report.get('kernel_sha256') != details['sha256'] or
            report.get('source_restored') is not True or
            report.get('physical_boot_experiment') is not True or
            report.get('linux_mounts_experiment') is not True or
            report.get('bti_enforcement_disabled') is not True or
            report.get('startup_entry_mode') != 'kdk-bridge' or
            only_arm64e_uuid(report.get('uuid_output', '')) != actual_uuid):
        raise ValueError('Linux personality build report no longer verifies the artifact')
    return kernel


def plan():
    inspected = build_for_mac.inspect(require_local_kdk=True)
    target = inspected['target']
    directory = host_directory(target)
    receipt_path = directory / 'linux-personality-receipt.json'
    result = {'schema': 1, 'action': 'read-only offline KC link plan',
              'target': target, 'personality_receipt': str(receipt_path),
              'collection': str(directory / 'full-stock.kc'),
              'link_receipt': str(directory / 'full-stock-link-receipt.json'),
              'ready_to_link': False, 'installed': False,
              'boot_qualified': False, 'driver_compatibility_proven': False}
    if not receipt_path.is_file():
        result['next_step'] = 'build_for_mac.py --profile linux --build on this Mac'
        return result
    receipt = read_json(receipt_path)
    kernel = verify_personality(receipt, inspected)
    result.update(ready_to_link=True, kernel=str(kernel),
                  personality_receipt_sha256=build_for_mac.digest(receipt_path),
                  kernel_sha256=receipt['kernel']['sha256'],
                  kernel_uuid=receipt['kernel']['uuid'])
    return result


def verify_stock(inventory, stock, target, output_dir):
    if (inventory.get('model') != target['model'] or
            inventory.get('board') != target['board'] or
            inventory.get('product_build') != target['build'] or
            stock.get('board') != target['board'] or
            stock.get('product_build') != target['build']):
        raise ValueError('fresh stock inventory does not match the running target')
    source = Path(inventory['boot_objects']) / 'System/Library/Caches/com.apple.kernelcaches/kernelcache'
    extracted = output_dir / 'stock-boot.kc'
    if (stock.get('source') != str(source) or
            stock.get('source_sha256') != build_for_mac.digest(source) or
            stock.get('extracted') != str(extracted) or
            stock.get('extracted_sha256') != build_for_mac.digest(extracted) or
            stock.get('loaded_ids_absent_from_boot_collection') or
            stock.get('loaded_uuid_mismatches')):
        raise ValueError('fresh stock boot collection or loaded-driver inventory did not verify')
    entries = stock_collection.fileset_entries(extracted.read_bytes())
    if entries != stock.get('entries'):
        raise ValueError('stock collection receipt differs from extracted fileset')
    stock_by_id = {item['identifier']: item['uuid'] for item in entries}
    if (stock_by_id.get('com.apple.kernel') != target['stock_kernel_uuid'] or
            len(stock_by_id) != len(entries) or
            any(not identifier.startswith('com.apple.') or not value
                for identifier, value in stock_by_id.items())):
        raise ValueError('stock boot collection is not the running Apple kernel and driver set')
    for item in inventory['loaded_drivers']:
        identifier = item['identifier']
        if not identifier.startswith('com.apple.kpi.') and stock_by_id.get(identifier) != item['uuid']:
            raise ValueError(f'loaded driver {identifier} differs from stock boot collection')
    return entries


def verify_linked_entries(entries, stock_entries, kernel_uuid):
    actual = {item['identifier']: item['uuid'] for item in entries}
    stock = {item['identifier']: item['uuid'] for item in stock_entries}
    missing = sorted(stock.keys() - actual.keys())
    extra = sorted(actual.keys() - stock.keys())
    changed = sorted(identifier for identifier in stock.keys() - {'com.apple.kernel'}
                     if actual.get(identifier) != stock[identifier])
    if (len(actual) != len(entries) or len(stock) != len(stock_entries) or
            missing or extra or changed or actual.get('com.apple.kernel') != kernel_uuid):
        raise ValueError(f'linked fileset differs from stock IDs/driver UUIDs or custom kernel: '
                         f'missing={missing}, extra={extra}, changed={changed}, '
                         f'kernel={actual.get("com.apple.kernel")}')
    return {'entry_count': len(entries), 'stock_driver_uuid_count': len(entries) - 1,
            'kernel_uuid': kernel_uuid, 'exact_stock_ids': True,
            'unchanged_stock_driver_uuids': True}


def link():
    initial = plan()
    if not initial['ready_to_link']:
        raise ValueError('compile the Linux personality for this Mac before linking')
    target = initial['target']
    directory = host_directory(target)
    references = directory / 'driver-check'
    references.mkdir(parents=True, exist_ok=True)
    with contextlib.redirect_stdout(sys.stderr):
        inventory = stock_inventory.main(references)
        stock = stock_collection.main(references)
    stock_entries = verify_stock(inventory, stock, target, references)
    if plan() != initial:
        raise ValueError('host or Linux personality changed while collecting stock drivers')
    receipt = read_json(directory / 'linux-personality-receipt.json')
    kdk = Path(receipt['kdk']['path'])
    roots = sorted(item['identifier'] for item in stock_entries
                   if item['identifier'] != 'com.apple.kernel' and
                   not item['identifier'].startswith('com.apple.kpi.'))
    if not roots or not (kdk / 'System/Library/Extensions').is_dir():
        raise ValueError('matching local KDK driver repository is missing')
    collection = directory / 'full-stock.kc'
    temporary = directory / ('full-stock-' + uuid.uuid4().hex + '.kc')
    command = ['kmutil', 'create', '--arch', 'arm64e', '--variant-suffix', 'release',
               '--new', 'boot', '--strip', 'none', '--kernel', initial['kernel'],
               '--boot-path', str(temporary), '--no-variant-extension',
               '--repository', str(kdk / 'System/Library/Extensions'),
               '--volume-root', '/', '--kdk', str(kdk), '--build', target['build'],
               '--explicit-only']
    for identifier in roots:
        command += ['--bundle-identifier', identifier]
    atomic_json(directory / 'full-stock-command.json', command)
    try:
        with (directory / 'full-stock-link.log').open('w') as stream:
            completed = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT)
        if completed.returncode:
            raise RuntimeError(f'kmutil create failed ({completed.returncode}); see {directory / "full-stock-link.log"}')
        linked_entries = stock_collection.fileset_entries(temporary.read_bytes())
        verification = verify_linked_entries(linked_entries, stock_entries, initial['kernel_uuid'])
        inspection = subprocess.run(['kmutil', 'inspect', '--boot-path', str(temporary),
                                     '--no-variant-extension', '--no-header'],
                                    text=True, capture_output=True)
        (directory / 'full-stock-inspection.txt').write_text(inspection.stdout + inspection.stderr)
        if inspection.returncode:
            raise ValueError(f'kmutil inspect rejected the linked collection ({inspection.returncode})')
        if plan() != initial:
            raise ValueError('host or Linux personality changed during collection linking')
        verify_stock(inventory, stock, target, references)
        linked_sha = build_for_mac.digest(temporary)
        temporary.replace(collection)
        result = {'schema': 1, 'state': 'linked-offline', 'target': target,
                  'personality_receipt': str(directory / 'linux-personality-receipt.json'),
                  'personality_receipt_sha256': initial['personality_receipt_sha256'],
                  'source': receipt['source'], 'kdk': receipt['kdk'],
                  'kernel': receipt['kernel'], 'stock_inventory': str(references / 'stock-inventory.json'),
                  'stock_inventory_sha256': build_for_mac.digest(references / 'stock-inventory.json'),
                  'stock_collection_receipt': str(references / 'stock-collection.json'),
                  'stock_collection_sha256': stock['extracted_sha256'],
                  'stock_boot_object_sha256': stock['source_sha256'],
                  'stock_kernel_uuid': target['stock_kernel_uuid'],
                  'collection': str(collection), 'collection_sha256': linked_sha,
                  'driver_variant': 'release', 'explicit_bundle_identifiers': roots,
                  'verification': verification, 'kernel_collection_linked': True,
                  'driver_compatibility_proven': False,
                  'boot_qualified': False, 'installed': False,
                  'arch_userspace_booted': False}
        receipt_path = directory / 'full-stock-link-receipt.json'
        atomic_json(receipt_path, result)
        return {'receipt': str(receipt_path), **result}
    finally:
        temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--link', action='store_true',
                        help='refresh stock inventory and link/inspect an offline KC')
    args = parser.parse_args()
    try:
        print(json.dumps(link() if args.link else plan(), indent=2))
    except (OSError, ValueError, RuntimeError, KeyError, json.JSONDecodeError,
            subprocess.CalledProcessError) as error:
        parser.exit(1, f'Mac offline collection link refused: {error}\n')


if __name__ == '__main__':
    main()
