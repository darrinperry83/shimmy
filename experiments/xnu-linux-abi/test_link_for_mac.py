#!/usr/bin/env python3
"""Target and exact-fileset controls for the offline per-Mac KC linker."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import link_for_mac as link


STOCK_UUID = '24CFFB64-4032-38AF-AD6A-48C74B5137BD'
CUSTOM_UUID = '1316C8CD-A918-3136-BBD7-585213331127'
DRIVER_UUID = 'A2CCE01E-BA26-3159-820B-9AD4A00646C9'


class OfflineLinkTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.out = (Path(self.temp.name) / 'out').resolve()
        self.target = {'model': 'Mac14,5', 'board': 'j414cap', 'build': '25F80',
                       'machine': 'T6020', 'stock_kernel_uuid': STOCK_UUID,
                       'xnu_version': 'xnu-test', 'kernel_version': 'Darwin test'}
        self.source = {'state': 'verified', 'path': str(self.out / 'xnu'), 'commit': 'abc'}
        self.kdk = {'state': 'verified', 'path': str(self.out / 'Pinned.kdk'),
                    'stock_kernel_uuid': STOCK_UUID}
        self.inspected = {'target': self.target, 'source': self.source, 'kdk': self.kdk,
                          'pinned_release': 'macOS 26.5.1 (25F80)', 'sdk_version': '26.5'}
        self.kernel = (self.out / 't6020/profile/obj/DEVELOPMENT_ARM64_T6020/'
                       'kernel.development.t6020')
        self.kernel.parent.mkdir(parents=True)
        self.kernel.write_bytes(b'custom kernel')
        self.report_path = self.kernel.parents[2] / 'build-result.json'
        kernel_hash = hashlib.sha256(self.kernel.read_bytes()).hexdigest()
        uuid_output = 'UUID: ' + CUSTOM_UUID + ' (arm64e) '
        self.report_path.write_text(json.dumps({
            'state': 'built', 'returncode': 0, 'machine': 'T6020',
            'kernel': str(self.kernel), 'kernel_sha256': kernel_hash,
            'source_restored': True, 'physical_boot_experiment': True,
            'linux_mounts_experiment': True, 'bti_enforcement_disabled': True,
            'startup_entry_mode': 'kdk-bridge', 'uuid_output': uuid_output}))
        self.directory = self.out / 'host-builds/25F80/Mac14,5-j414cap-t6020'
        self.directory.mkdir(parents=True)
        self.personality = self.directory / 'linux-personality-receipt.json'
        self.personality.write_text(json.dumps({
            'schema': 1, 'state': 'compiled', 'profile': 'linux-personality',
            'target': self.target, 'source': self.source, 'kdk': self.kdk,
            'pinned_release': self.inspected['pinned_release'],
            'sdk_version': self.inspected['sdk_version'],
            'physical_init_selection': True,
            'kernel': {'path': str(self.kernel), 'sha256': kernel_hash,
                       'uuid': CUSTOM_UUID, 'architecture': 'arm64e'},
            'build_report': str(self.report_path)}))
        self.patches = [mock.patch.object(link, 'OUT', self.out),
                        mock.patch.object(link.build_for_mac, 'inspect',
                                          return_value=self.inspected),
                        mock.patch.object(link.subprocess, 'check_output',
                                          return_value=uuid_output)]
        for patch in self.patches:
            patch.start()
            self.addCleanup(patch.stop)

    def test_plan_only_reads_and_verifies_compiled_personality(self):
        before = sorted(str(path) for path in self.out.rglob('*'))
        with mock.patch.object(link.subprocess, 'run') as run:
            result = link.plan()
        self.assertTrue(result['ready_to_link'])
        self.assertEqual(result['kernel_uuid'], CUSTOM_UUID)
        self.assertFalse(result['installed'])
        self.assertFalse(result['boot_qualified'])
        self.assertEqual(before, sorted(str(path) for path in self.out.rglob('*')))
        run.assert_not_called()

    def test_receipt_rejects_other_board_and_changed_kernel(self):
        different = dict(self.inspected, target=dict(self.target, board='j999ap'))
        with mock.patch.object(link.build_for_mac, 'inspect', return_value=different):
            result = link.plan()
            self.assertFalse(result['ready_to_link'])
        self.kernel.write_bytes(b'changed kernel')
        with self.assertRaisesRegex(ValueError, 'SHA-256 changed'):
            link.plan()

    def test_receipt_rejects_changed_uuid_and_build_report(self):
        with mock.patch.object(link.subprocess, 'check_output',
                               return_value='UUID: ' + STOCK_UUID + ' (arm64e)'):
            with self.assertRaisesRegex(ValueError, 'UUID changed'):
                link.plan()
        report = json.loads(self.report_path.read_text())
        report['source_restored'] = False
        self.report_path.write_text(json.dumps(report))
        with self.assertRaisesRegex(ValueError, 'build report'):
            link.plan()

    def stock_fixture(self):
        references = self.directory / 'driver-check'
        references.mkdir()
        boot = Path(self.temp.name) / 'stock-boot'
        source = boot / 'System/Library/Caches/com.apple.kernelcaches/kernelcache'
        source.parent.mkdir(parents=True)
        source.write_bytes(b'img4 stock')
        extracted = references / 'stock-boot.kc'
        extracted.write_bytes(b'decoded stock')
        entries = [{'identifier': 'com.apple.kernel', 'uuid': STOCK_UUID},
                   {'identifier': 'com.apple.driver.Example', 'uuid': DRIVER_UUID}]
        inventory = {'model': 'Mac14,5', 'board': 'j414cap',
                     'product_build': '25F80', 'boot_objects': str(boot),
                     'loaded_drivers': [dict(entries[1])]}
        stock = {'board': 'j414cap', 'product_build': '25F80',
                 'source': str(source), 'source_sha256': link.build_for_mac.digest(source),
                 'extracted': str(extracted),
                 'extracted_sha256': link.build_for_mac.digest(extracted),
                 'entries': entries, 'loaded_ids_absent_from_boot_collection': [],
                 'loaded_uuid_mismatches': []}
        (references / 'stock-inventory.json').write_text(json.dumps(inventory))
        (references / 'stock-collection.json').write_text(json.dumps(stock))
        return references, inventory, stock, entries

    def test_stock_inventory_checks_running_kernel_and_loaded_uuids(self):
        references, inventory, stock, entries = self.stock_fixture()
        with mock.patch.object(link.stock_collection, 'fileset_entries', return_value=entries):
            self.assertEqual(link.verify_stock(inventory, stock, self.target, references), entries)
            inventory['loaded_drivers'][0]['uuid'] = STOCK_UUID
            with self.assertRaisesRegex(ValueError, 'loaded driver'):
                link.verify_stock(inventory, stock, self.target, references)

    def test_linked_collection_requires_exact_ids_and_every_stock_uuid(self):
        stock = [{'identifier': 'com.apple.kernel', 'uuid': STOCK_UUID},
                 {'identifier': 'com.apple.driver.Example', 'uuid': DRIVER_UUID}]
        linked = [dict(stock[0], uuid=CUSTOM_UUID), stock[1]]
        self.assertEqual(link.verify_linked_entries(linked, stock, CUSTOM_UUID)
                         ['stock_driver_uuid_count'], 1)
        for broken in (linked[:-1], linked + [dict(identifier='com.apple.extra', uuid=DRIVER_UUID)],
                       [linked[0], dict(linked[1], uuid=STOCK_UUID)],
                       [dict(linked[0], uuid=STOCK_UUID), linked[1]]):
            with self.assertRaisesRegex(ValueError, 'linked fileset differs'):
                link.verify_linked_entries(broken, stock, CUSTOM_UUID)

    def test_explicit_link_keeps_output_offline_and_records_limits(self):
        references, inventory, stock, entries = self.stock_fixture()
        (Path(self.kdk['path']) / 'System/Library/Extensions').mkdir(parents=True)
        linked = [dict(entries[0], uuid=CUSTOM_UUID), entries[1]]

        def fileset(data):
            return entries if data == b'decoded stock' else linked

        def run(command, **kwargs):
            if command[1] == 'create':
                Path(command[command.index('--boot-path') + 1]).write_bytes(b'linked')
                return subprocess.CompletedProcess(command, 0)
            if command[1] == 'inspect':
                return subprocess.CompletedProcess(command, 0, stdout='ok', stderr='')
            raise AssertionError(command)

        with (mock.patch.object(link.stock_inventory, 'main', return_value=inventory),
              mock.patch.object(link.stock_collection, 'main', return_value=stock),
              mock.patch.object(link.stock_collection, 'fileset_entries', side_effect=fileset),
              mock.patch.object(link.subprocess, 'run', side_effect=run) as runner):
            result = link.link()
        self.assertTrue(result['kernel_collection_linked'])
        self.assertFalse(result['driver_compatibility_proven'])
        self.assertFalse(result['boot_qualified'])
        self.assertFalse(result['installed'])
        self.assertEqual(result['verification']['stock_driver_uuid_count'], 1)
        self.assertEqual((self.directory / 'full-stock.kc').read_bytes(), b'linked')
        self.assertEqual([call.args[0][1] for call in runner.call_args_list],
                         ['create', 'inspect'])
        self.assertEqual(json.loads(Path(result['receipt']).read_text())['target'], self.target)


if __name__ == '__main__':
    unittest.main()
