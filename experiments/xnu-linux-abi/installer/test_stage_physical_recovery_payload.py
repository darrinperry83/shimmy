#!/usr/bin/env python3
"""Focused checks for exclusive, gated Recovery payload staging."""

from pathlib import Path
import hashlib
import json
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_physical_recovery_payload as payload


class RecoveryPayloadTests(unittest.TestCase):
    def test_copy_rechecks_source_bytes_and_refuses_tamper(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / 'source'
            source.write_bytes(b'physical kernel candidate')
            checksum = hashlib.sha256(source.read_bytes()).hexdigest()
            descriptor = payload.os.open(root, payload.os.O_RDONLY | payload.os.O_DIRECTORY)
            try:
                with mock.patch.object(payload.os, 'fchown'):
                    payload.copy_file(descriptor, 'copy', source, None,
                                      {'size': source.stat().st_size, 'sha256': checksum}, 0o644)
                    self.assertEqual((root / 'copy').read_bytes(), source.read_bytes())
                    with self.assertRaisesRegex(ValueError, 'changed while copying'):
                        payload.copy_file(descriptor, 'tampered', source, None,
                                          {'size': source.stat().st_size,
                                           'sha256': hashlib.sha256(b'other').hexdigest()}, 0o644)
            finally:
                payload.os.close(descriptor)

    def test_atomic_publish_refuses_existing_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'prepared').mkdir()
            (root / 'prepared' / 'complete').write_text('yes')
            descriptor = payload.os.open(root, payload.os.O_RDONLY | payload.os.O_DIRECTORY)
            try:
                payload.exclusive_rename(descriptor, 'prepared', 'published')
                self.assertTrue((root / 'published/complete').is_file())
                (root / 'new').mkdir()
                (root / 'new' / 'fresh').write_text('data')
                with self.assertRaises(FileExistsError):
                    payload.exclusive_rename(descriptor, 'new', 'published')
                self.assertTrue((root / 'published/complete').is_file())
                self.assertTrue((root / 'new/fresh').is_file())
            finally:
                payload.os.close(descriptor)

    def test_default_plan_never_builds_commands_when_gate_fails(self):
        gate = {
            'candidate_kernel_uuid': '1316C8CD-A918-3136-BBD7-585213331127',
            'ready_for_controlled_physical_attempt': False,
            'blockers': ['root absent'],
        }
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            with (mock.patch.object(payload.boot, 'inspect', return_value=gate),
                  mock.patch.object(payload.boot, 'DATA', data),
                  mock.patch.object(payload, 'source_inventory') as inventory):
                result = payload.inspect(Path(temp) / 'candidate')
            inventory.assert_not_called()
            self.assertFalse(result['stageable'])
            self.assertNotIn('recovery_commands_after_stage', result)

    def test_explicit_stage_requires_root_before_touching_gate(self):
        with (mock.patch.object(payload.os, 'geteuid', return_value=501),
              mock.patch.object(payload.boot, 'inspect') as gate):
            with self.assertRaises(PermissionError):
                payload.stage(Path('/missing'))
            gate.assert_not_called()

    def test_initial_stage_reports_the_published_legacy_target(self):
        kernel = '1316C8CD-A918-3136-BBD7-585213331127'
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory) / 'RDXNU-Test - Data'
            data.mkdir()
            gate = {'ready_for_controlled_physical_attempt': True,
                    'candidate_kernel_uuid': kernel}
            sources = {'payload-receipt.json': (None, b'{}')}
            inventory = {'physical_recovery.sh': {'sha256': 'a' * 64, 'size': 1},
                         'sha256': {'sha256': 'b' * 64, 'size': 1}}
            receipt = {'kernel_uuid': kernel, 'collection_sha256': 'c' * 64}
            with (mock.patch.object(payload.os, 'geteuid', return_value=0),
                  mock.patch.object(payload.boot, 'DATA', data),
                  mock.patch.object(payload.boot, 'inspect', return_value=gate),
                  mock.patch.object(payload.volume, 'container',
                                    return_value={'ContainerReference': 'diskX',
                                                  'CapacityFree': 20_000_000_000}),
                  mock.patch.object(payload.volume, 'expected_volume',
                                    return_value={'WritableVolume': True,
                                                  'APFSContainerReference': 'diskX'}),
                  mock.patch.object(payload, 'inspect',
                                    return_value={'stageable': True}),
                  mock.patch.object(payload, 'source_inventory',
                                    return_value=(sources, inventory)),
                  mock.patch.object(payload, 'shortcut_command', return_value='go'),
                  mock.patch.object(payload, 'publish_payload', return_value=receipt),
                  mock.patch.object(payload, 'publish_shortcut')):
                result = payload.stage(Path(directory) / 'candidate')
            self.assertEqual(result['payload_directory'],
                             str(data / payload.payload_name(kernel)))

    def test_payload_name_uses_only_kernel_uuid(self):
        kernel = '1316C8CD-A918-3136-BBD7-585213331127'
        legacy = 'rdxnu-arch-attempt-1316c8cd-a918-3136-bbd7-585213331127'
        self.assertEqual(payload.payload_name(kernel), legacy)
        self.assertEqual(payload.payload_name(kernel, 'a' * 64), legacy + '-h' + 'a' * 64)
        with self.assertRaises(ValueError):
            payload.payload_name('../Macintosh HD')
        with self.assertRaisesRegex(ValueError, 'helper SHA-256'):
            payload.payload_name(kernel, 'a' * 16)

    def test_revision_stages_new_directory_then_repoints_only_verified_shortcut(self):
        kernel = '1316C8CD-A918-3136-BBD7-585213331127'
        old_helper, new_helper, tool, old_receipt_sha = 'a' * 64, 'b' * 64, 'c' * 64, 'd' * 64
        receipt_data = json.dumps({'current': True}).encode()
        new_receipt_sha = hashlib.sha256(receipt_data).hexdigest()
        old_receipt = {'kernel_uuid': kernel,
                       'files': {'physical_recovery.sh': {'sha256': old_helper},
                                 'sha256': {'sha256': tool}}}
        new_receipt = {'kernel_uuid': kernel, 'collection_sha256': 'e' * 64,
                       'files': {'physical_recovery.sh': {'sha256': new_helper},
                                 'sha256': {'sha256': tool}}}
        with tempfile.TemporaryDirectory() as directory:
            volumes = Path(directory)
            data = volumes / 'RDXNU-Test - Data'
            data.mkdir()
            old_name = payload.payload_name(kernel)
            new_name = payload.payload_name(kernel, new_helper)
            (data / old_name).mkdir()
            gate = {'ready_for_controlled_physical_attempt': True,
                    'candidate_kernel_uuid': kernel,
                    'recovery_payload_plan': {
                        'revision_payload_directory': str(data / new_name)}}
            sources = {'payload-receipt.json': (None, receipt_data)}
            inventory = {'physical_recovery.sh': {'sha256': new_helper, 'size': 5},
                         'sha256': {'sha256': tool, 'size': 5}}
            payload.publish_shortcut(data, payload.shortcut_bytes(
                old_name, old_receipt_sha, old_helper, tool))

            def frozen(path, *_):
                if path == data / old_name:
                    return old_receipt, old_receipt_sha
                if path == data / new_name and path.is_dir():
                    return new_receipt, new_receipt_sha
                raise ValueError('unexpected frozen payload')

            def publish(*_):
                (data / new_name).mkdir()
                return new_receipt

            install_plan = {'install_command': 'sh /Volumes/RDXNU*Data/install',
                            'state': 'verified', 'publication_state': 'published',
                            'install_sha256': 'f' * 64}

            with (mock.patch.object(payload.os, 'geteuid', return_value=0),
                  mock.patch.object(payload.boot, 'DATA', data),
                  mock.patch.object(payload.boot, 'inspect', return_value=gate),
                  mock.patch.object(payload.volume, 'container',
                                    return_value={'ContainerReference': 'diskX',
                                                  'CapacityFree': 20_000_000_000}),
                  mock.patch.object(payload.volume, 'expected_volume',
                                    return_value={'WritableVolume': True,
                                                  'APFSContainerReference': 'diskX'}),
                  mock.patch.object(payload, 'VOLUMES', volumes),
                  mock.patch.object(payload, 'verify_frozen_payload', side_effect=frozen),
                  mock.patch.object(payload, 'verify_payload', return_value=new_receipt),
                  mock.patch.object(payload, 'source_inventory',
                                    return_value=(sources, inventory)),
                  mock.patch.object(payload.os, 'fchown'),
                  mock.patch.object(payload, 'publish_payload', side_effect=publish) as copy,
                  mock.patch.object(payload.install_wrapper, 'publish',
                                    side_effect=[ValueError('interrupted install publication'),
                                                 install_plan]) as publish_install):
                with self.assertRaisesRegex(ValueError, 'interrupted install publication'):
                    payload.stage_revision(volumes / 'candidate')
                self.assertEqual((data / 'go').read_bytes(), payload.shortcut_bytes(
                    new_name, new_receipt_sha, new_helper, tool))
                second = payload.stage_revision(volumes / 'candidate')
            self.assertEqual(publish_install.call_count, 2)
            self.assertEqual(second['state'], 'verified-existing-revision')
            self.assertEqual(second['install_command'], install_plan['install_command'])
            self.assertEqual(second['install_publication_state'], 'published')
            self.assertEqual(copy.call_count, 1)
            self.assertTrue((data / old_name).is_dir())
            self.assertEqual((data / 'go').read_bytes(), payload.shortcut_bytes(
                new_name, new_receipt_sha, new_helper, tool))
            self.assertFalse(second['boot_configured'])

    def test_revision_migrates_verified_v2_go_pinned_to_prior_revision(self):
        kernel = '1316C8CD-A918-3136-BBD7-585213331127'
        legacy_helper, prior_helper, next_helper = 'a' * 64, 'b' * 64, 'c' * 64
        tool, legacy_sha, prior_sha = 'd' * 64, 'e' * 64, 'f' * 64
        receipt_data = b'{"next":true}\n'
        next_sha = hashlib.sha256(receipt_data).hexdigest()
        with tempfile.TemporaryDirectory() as directory:
            volumes = Path(directory)
            data = volumes / 'RDXNU-Test - Data'
            data.mkdir()
            legacy = data / payload.payload_name(kernel)
            prior = data / payload.payload_name(kernel, prior_helper)
            next_dir = data / payload.payload_name(kernel, next_helper)
            legacy.mkdir()
            prior.mkdir()
            gate = {'ready_for_controlled_physical_attempt': True,
                    'candidate_kernel_uuid': kernel,
                    'recovery_payload_plan': {
                        'revision_payload_directory': str(next_dir)}}
            sources = {'payload-receipt.json': (None, receipt_data)}
            inventory = {'physical_recovery.sh': {'sha256': next_helper, 'size': 5},
                         'sha256': {'sha256': tool, 'size': 5}}

            def receipt(helper):
                return {'kernel_uuid': kernel, 'collection_sha256': '1' * 64,
                        'files': {'physical_recovery.sh': {'sha256': helper},
                                  'sha256': {'sha256': tool}}}

            def frozen(path, *_):
                if path == legacy:
                    return receipt(legacy_helper), legacy_sha
                if path == prior:
                    return receipt(prior_helper), prior_sha
                if path == next_dir and path.is_dir():
                    return receipt(next_helper), next_sha
                raise ValueError('unexpected frozen payload')

            old_go = payload.shortcut_bytes(prior.name, prior_sha, prior_helper,
                                            tool, version=2)
            payload.publish_shortcut(data, old_go)
            before = {legacy: list(legacy.iterdir()), prior: list(prior.iterdir())}

            def publish(*_):
                next_dir.mkdir()
                return receipt(next_helper)

            install_plan = {'install_command': 'sh /Volumes/RDXNU*Data/install',
                            'state': 'verified', 'publication_state': 'published',
                            'install_sha256': '2' * 64}

            with (mock.patch.object(payload.os, 'geteuid', return_value=0),
                  mock.patch.object(payload.boot, 'DATA', data),
                  mock.patch.object(payload.boot, 'inspect', return_value=gate),
                  mock.patch.object(payload.volume, 'container',
                                    return_value={'ContainerReference': 'diskX',
                                                  'CapacityFree': 20_000_000_000}),
                  mock.patch.object(payload.volume, 'expected_volume',
                                    return_value={'WritableVolume': True,
                                                  'APFSContainerReference': 'diskX'}),
                  mock.patch.object(payload, 'VOLUMES', volumes),
                  mock.patch.object(payload, 'verify_frozen_payload', side_effect=frozen),
                  mock.patch.object(payload, 'verify_payload', return_value=receipt(next_helper)),
                  mock.patch.object(payload, 'source_inventory',
                                    return_value=(sources, inventory)),
                  mock.patch.object(payload.os, 'fchown'),
                  mock.patch.object(payload, 'publish_payload', side_effect=publish) as copy,
                  mock.patch.object(payload.install_wrapper, 'publish',
                                    return_value=install_plan) as publish_install):
                first = payload.stage_revision(volumes / 'candidate')
                # Simulate interruption after publication but before go switches.
                (data / 'go').write_bytes(old_go)
                second = payload.stage_revision(volumes / 'candidate')
                third = payload.stage_revision(volumes / 'candidate')
            self.assertEqual(copy.call_count, 1)
            self.assertEqual(publish_install.call_count, 3)
            self.assertEqual(first['state'], 'published-revision')
            self.assertEqual(second['state'], 'verified-existing-revision')
            self.assertEqual(third['state'], 'verified-existing-revision')
            self.assertEqual(first['previous_payload_directory'], str(prior))
            self.assertEqual(first['previous_shortcut_version'], 2)
            self.assertEqual({legacy: list(legacy.iterdir()), prior: list(prior.iterdir())},
                             before)
            self.assertEqual((data / 'go').read_bytes(), payload.shortcut_bytes(
                next_dir.name, next_sha, next_helper, tool, version=3))

    def test_revision_refuses_ambiguous_or_altered_prior_shortcut(self):
        kernel = '1316C8CD-A918-3136-BBD7-585213331127'
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            old = data / payload.payload_name(kernel)
            old.mkdir()
            bad = data / (old.name + '-hshort')
            bad.mkdir()
            gate = {'ready_for_controlled_physical_attempt': True,
                    'candidate_kernel_uuid': kernel,
                    'recovery_payload_plan': {
                        'revision_payload_directory': str(data / payload.payload_name(
                            kernel, 'b' * 64))}}
            sources = {'payload-receipt.json': (None, b'{}')}
            inventory = {'physical_recovery.sh': {'sha256': 'b' * 64, 'size': 5},
                         'sha256': {'sha256': 'c' * 64, 'size': 5}}
            old_receipt = {'files': {'physical_recovery.sh': {'sha256': 'a' * 64},
                                     'sha256': {'sha256': 'c' * 64}}}
            with (mock.patch.object(payload.os, 'geteuid', return_value=0),
                  mock.patch.object(payload.boot, 'DATA', data),
                  mock.patch.object(payload.boot, 'inspect', return_value=gate),
                  mock.patch.object(payload.volume, 'container',
                                    return_value={'ContainerReference': 'diskX',
                                                  'CapacityFree': 20_000_000_000}),
                  mock.patch.object(payload.volume, 'expected_volume',
                                    return_value={'WritableVolume': True,
                                                  'APFSContainerReference': 'diskX'}),
                  mock.patch.object(payload, 'shortcut_command', return_value='go'),
                  mock.patch.object(payload, 'verify_frozen_payload',
                                    return_value=(old_receipt, 'd' * 64)),
                  mock.patch.object(payload, 'source_inventory',
                                    return_value=(sources, inventory)),
                  mock.patch.object(payload, 'publish_payload') as publish):
                with self.assertRaisesRegex(ValueError, 'ambiguous Recovery revision'):
                    payload.stage_revision(data / 'candidate')
                bad.rmdir()
                (data / 'go').write_bytes(b'changed')
                with self.assertRaisesRegex(ValueError, 'unambiguous verified prior'):
                    payload.stage_revision(data / 'candidate')
            publish.assert_not_called()

    def test_revision_requires_root_before_any_gate_access(self):
        with (mock.patch.object(payload.os, 'geteuid', return_value=501),
              mock.patch.object(payload.boot, 'inspect') as inspect):
            with self.assertRaises(PermissionError):
                payload.stage_revision(Path('/missing'))
            inspect.assert_not_called()

    def test_printed_recovery_commands_stop_at_read_only_policy_inspection(self):
        commands = payload.command_text(Path('/Volumes/RDXNU-Test - Data/payload'))
        self.assertIn(' inspect', commands['inspect'])
        self.assertIn('bputil -d -v', commands['display_test_group_policy'])
        self.assertNotIn('configure', commands['inspect'])
        self.assertFalse(any('bputil -n' in value for value in commands.values()))
        self.assertFalse(any('prepare-restore' in value for value in commands.values()))


if __name__ == '__main__':
    unittest.main()
