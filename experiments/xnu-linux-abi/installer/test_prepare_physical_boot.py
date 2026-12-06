#!/usr/bin/env python3
"""Focused static-gate checks; never stage or authorize a physical boot."""

from pathlib import Path
import hashlib
import json
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prepare_physical_boot as gate


def stage_case():
    assets = {'/sbin/rdxnu-init': (7, 'a' * 64)}
    assets.update({f'/System/Library/dyld/cache-{i}': (i + 1, str(i) * 64)
                   for i in range(1, 18)})
    receipt = {
        'schema': 1, 'state': 'staged',
        'model': gate.volume.MODEL, 'build': gate.volume.BUILD,
        'target_system_uuid': gate.volume.TEST_SYSTEM,
        'target_group_uuid': gate.volume.TEST_GROUP,
        'container_uuid': gate.volume.CONTAINER_UUID,
        'cache_location': '/System/Library/dyld',
        'cache_lookup_boot_proven': False,
        'runtime_files_staged_and_verified': True,
        'physical_process1_observed': False,
        'bootable': False,
        'assets': [{'destination': path, 'size': size, 'sha256': sha}
                   for path, (size, sha) in assets.items()],
        'directories': [{'path': path, 'mode': oct(mode)}
                        for path, mode in gate.REQUIRED_DIRS.items()],
    }
    manifest = {'native_init_sha256': 'a' * 64}
    return receipt, assets, manifest


class PhysicalBootGateTests(unittest.TestCase):
    def test_recovery_plan_binds_revision_path_to_full_helper_digest(self):
        kernel = '1316C8CD-A918-3136-BBD7-585213331127'
        manifest = {'kernel_uuid': kernel, 'collection_sha256': 'a' * 64}
        with (mock.patch.object(gate, 'regular'),
              mock.patch.object(gate, 'digest', side_effect=['b' * 64, 'c' * 64])):
            plan = gate.recovery_plan(Path('/candidate'), manifest)
        legacy = 'rdxnu-arch-attempt-' + kernel.lower()
        self.assertEqual(plan['payload_directory'], str(gate.DATA / legacy))
        self.assertEqual(plan['revision_payload_directory'],
                         str(gate.DATA / (legacy + '-h' + 'b' * 64)))
        self.assertEqual(plan['recovery_helper_sha256'], 'b' * 64)

    def test_stage_receipt_binds_all_assets_and_target(self):
        receipt, assets, manifest = stage_case()
        gate.validate_stage_receipt(receipt, assets, manifest)
        receipt['assets'][0]['sha256'] = 'b' * 64
        with self.assertRaisesRegex(ValueError, 'asset set disagrees'):
            gate.validate_stage_receipt(receipt, assets, manifest)

    def test_partial_stage_receipt_is_rejected(self):
        receipt, assets, manifest = stage_case()
        receipt['state'] = 'staging'
        with self.assertRaisesRegex(ValueError, 'incomplete'):
            gate.validate_stage_receipt(receipt, assets, manifest)

    def test_symlinked_boot_parent_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            stub = Path(temp) / 'stub'
            outside = Path(temp) / 'outside'
            stub.mkdir()
            outside.mkdir()
            (stub / 'rdxnu').symlink_to(outside, target_is_directory=True)
            with mock.patch.object(gate.runtime, 'STUB', stub):
                with self.assertRaisesRegex(ValueError, 'parent is unsafe'):
                    gate.safe_target_path(stub / 'rdxnu/physical-root-handoff.conf')

    def test_missing_root_and_runtime_cannot_emit_recovery_plan(self):
        manifest = {'kernel_uuid': '1' * 36, 'collection_sha256': 'a' * 64,
                    'native_init_sha256': 'b' * 64}
        target = {'state': 'matching_stub'}
        runtime_state = {'container_uuid': gate.volume.CONTAINER_UUID,
                         'missing_destinations': ['/sbin/rdxnu-init'],
                         'conflicting_destinations': []}
        with tempfile.TemporaryDirectory() as temp:
            missing_receipt = Path(temp) / 'missing-stage.json'
            with (mock.patch.object(gate, 'verify_bundle', return_value=(manifest, {}, target)),
                  mock.patch.object(gate.volume, 'container', return_value={
                      'APFSContainerUUID': gate.volume.CONTAINER_UUID}),
                  mock.patch.object(gate.volume, 'expected_volume',
                                    return_value={'WritableVolume': False}),
                  mock.patch.object(gate.runtime, 'inspect', return_value=runtime_state),
                  mock.patch.object(gate.arch_root, 'inspect', return_value={'action': 'plan only'}),
                  mock.patch.object(gate, 'STAGE_RECEIPT', missing_receipt)):
                result = gate.inspect(Path(temp))
        self.assertFalse(result['ready_for_controlled_physical_attempt'])
        self.assertFalse(result['bootable'])
        self.assertNotIn('recovery_payload_plan', result)
        self.assertEqual(len(result['blockers']), 3)

    def test_writable_system_blocks_recovery_plan_even_with_staged_runtime(self):
        manifest = {'kernel_uuid': '1' * 36, 'collection_sha256': 'a' * 64,
                    'native_init_sha256': 'b' * 64}
        target = {'state': 'matching_stub'}
        runtime_state = {'container_uuid': gate.volume.CONTAINER_UUID,
                         'missing_destinations': [],
                         'conflicting_destinations': []}
        handoff = b'physical root handoff'
        root_uuid = '2' * 36
        with tempfile.TemporaryDirectory() as temp:
            handoff_file = Path(temp) / 'handoff'
            handoff_file.write_bytes(handoff)
            receipt_file = Path(temp) / 'handoff-receipt.json'
            receipt_file.write_text(json.dumps({
                'sha256': hashlib.sha256(handoff).hexdigest(),
                'destination': gate.arch_root.BOOT_HANDOFF,
                'volume_uuid': root_uuid,
                'container_uuid': gate.volume.CONTAINER_UUID,
            }))
            with (mock.patch.object(gate, 'verify_bundle', return_value=(manifest, {}, target)),
                  mock.patch.object(gate.volume, 'container', return_value={
                      'APFSContainerUUID': gate.volume.CONTAINER_UUID}),
                  mock.patch.object(gate.volume, 'expected_volume',
                                    return_value={'WritableVolume': True}),
                  mock.patch.object(gate.runtime, 'inspect', return_value=runtime_state),
                  mock.patch.object(gate.arch_root, 'inspect',
                                    return_value={'verified': True, 'volume_uuid': root_uuid}),
                  mock.patch.object(gate.arch_root, 'HANDOFF', handoff_file),
                  mock.patch.object(gate.arch_root, 'HANDOFF_RECEIPT', receipt_file),
                  mock.patch.object(gate, 'verify_stage', return_value=(True, None)),
                  mock.patch.object(gate, 'recovery_plan', return_value={'planned': True})):
                result = gate.inspect(Path(temp))
        self.assertFalse(result['ready_for_controlled_physical_attempt'])
        self.assertFalse(result['target_system_read_only'])
        self.assertEqual(result['blockers'],
                         ['RDXNU-Test System volume is not confirmed read-only'])
        self.assertNotIn('recovery_payload_plan', result)


if __name__ == '__main__':
    unittest.main()
