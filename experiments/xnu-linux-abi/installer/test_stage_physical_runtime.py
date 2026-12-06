#!/usr/bin/env python3
"""Safety checks for the explicit physical runtime staging transaction."""

import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_physical_runtime as stage


def sha(data):
    return hashlib.sha256(data).hexdigest()


class RuntimeStageTests(unittest.TestCase):
    def remount_plan(self):
        return dict(source_handoff_verified=True, target_system_writable=False,
                    stage_receipts='absent', assets=[{'target_status': 'missing'}],
                    unexpected_existing_directories=[],
                    required_directories={'/dev': 'missing', '/rdxnu/arch-root': 'missing'},
                    bytes_to_copy=100)

    def test_stage_rejects_nonroot_before_inspection(self):
        with (mock.patch.object(stage.os, 'geteuid', return_value=501),
              mock.patch.object(stage, 'inspect') as inspect):
            with self.assertRaisesRegex(PermissionError, 'requires root'):
                stage.stage()
            inspect.assert_not_called()

    def test_stage_rejects_unready_plan_before_any_disk_action(self):
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value={'stageable': False}),
              mock.patch.object(stage.volume, 'container') as container):
            with self.assertRaisesRegex(ValueError, 'not stageable'):
                stage.stage()
            container.assert_not_called()

    def test_receipt_binds_handoff_and_required_directories(self):
        assets = [dict(destination='/sbin/rdxnu-init', size=7, sha256=sha(b'initbin')),
                  dict(destination='/rdxnu/physical-root-handoff.conf',
                       size=7, sha256=sha(b'handoff'))]
        result = stage.receipt_data(assets)
        self.assertEqual(result['state'], 'staged')
        self.assertEqual(result['target_system_uuid'], stage.volume.TEST_SYSTEM)
        self.assertEqual(result['cache_location'], '/System/Library/dyld')
        self.assertEqual([item['destination'] for item in result['assets']],
                         [item['destination'] for item in assets])
        self.assertEqual(result['directories'], [
            {'path': '/dev', 'mode': '0o755'},
            {'path': '/rdxnu/arch-root', 'mode': '0o755'}])
        self.assertFalse(result['bootable'])

    def test_partial_receipt_is_not_verified(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / 'receipt.json'
            target = Path(temp) / 'target.json'
            out.write_text('{"state":"staging"}\n')
            with (mock.patch.object(stage, 'OUT_RECEIPT', out),
                  mock.patch.object(stage, 'TARGET_RECEIPT', target)):
                self.assertEqual(stage.receipt_status(stage.receipt_data([])), 'partial')

    def test_copy_is_exclusive_and_rejects_changed_source(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / 'stub'
            parent = root / 'sbin'
            parent.mkdir(parents=True)
            source = Path(temp) / 'source'
            source.write_bytes(b'verified runtime')

            def parent_fd(_parts, *, create, root_fd=None):
                self.assertTrue(create)
                return os.open(parent, os.O_RDONLY | os.O_DIRECTORY)

            with (mock.patch.object(stage.runtime, 'STUB', root),
                  mock.patch.object(stage, 'open_directory', side_effect=parent_fd),
                  mock.patch.object(stage.os, 'fchown')):
                with self.assertRaisesRegex(ValueError, 'changed runtime source while copying'):
                    stage.copy_exclusive(source, '/sbin/rdxnu-init',
                                         source.stat().st_size, sha(b'changed runtime'))
                self.assertFalse((parent / 'rdxnu-init').exists())
                self.assertFalse(list(parent.glob('.rdxnu-stage-*')))
                stage.copy_exclusive(source, '/sbin/rdxnu-init',
                                     source.stat().st_size, sha(source.read_bytes()))
                self.assertEqual((parent / 'rdxnu-init').read_bytes(), source.read_bytes())
                with self.assertRaisesRegex(ValueError, 'refusing existing runtime destination'):
                    stage.copy_exclusive(source, '/sbin/rdxnu-init',
                                         source.stat().st_size, sha(source.read_bytes()))

    def test_remount_stage_restores_read_only_after_copy_failure(self):
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value=self.remount_plan()),
              mock.patch.object(stage, 'verified_system_writable',
                                return_value={'CapacityFree': stage.volume.MIN_FREE + 1000}) as verify,
              mock.patch.object(stage, 'system_mount_state',
                                return_value=({}, True)),
              mock.patch.object(stage.subprocess, 'run') as mount,
              mock.patch.object(stage, 'remount_system_read_only') as restore,
              mock.patch.object(stage, 'stage', side_effect=ValueError('copy failed'))):
            with self.assertRaisesRegex(ValueError, 'copy failed'):
                stage.stage_with_remount()
            self.assertEqual([call.args[0][1:3] for call in mount.call_args_list],
                             [['-u', '-w']])
            self.assertEqual([call.args[0] for call in verify.call_args_list],
                             [False, True])
            restore.assert_called_once_with()

    def test_remount_failure_still_attempts_read_only_restore(self):
        failure = subprocess.CalledProcessError(1, 'mount -u -w')
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value=self.remount_plan()),
              mock.patch.object(stage, 'verified_system_writable',
                                return_value={'CapacityFree': stage.volume.MIN_FREE + 1000}),
              mock.patch.object(stage, 'system_mount_state',
                                return_value=({}, False)),
              mock.patch.object(stage.subprocess, 'run', side_effect=[failure]) as mount,
              mock.patch.object(stage, 'stage') as copy):
            with self.assertRaises(subprocess.CalledProcessError):
                stage.stage_with_remount()
            self.assertEqual(mount.call_count, 1)
            copy.assert_not_called()

    def test_remount_error_after_write_state_change_restores_read_only(self):
        failure = subprocess.CalledProcessError(1, 'mount -u -w')
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value=self.remount_plan()),
              mock.patch.object(stage, 'verified_system_writable',
                                return_value={'CapacityFree': stage.volume.MIN_FREE + 1000}),
              mock.patch.object(stage, 'system_mount_state', return_value=({}, True)),
              mock.patch.object(stage.subprocess, 'run', side_effect=[failure]) as mount,
              mock.patch.object(stage, 'remount_system_read_only') as restore,
              mock.patch.object(stage, 'stage') as copy):
            with self.assertRaises(subprocess.CalledProcessError):
                stage.stage_with_remount()
            self.assertEqual([call.args[0][1:3] for call in mount.call_args_list],
                             [['-u', '-w']])
            restore.assert_called_once_with()
            copy.assert_not_called()

    def test_restore_failure_is_reported_even_after_successful_copy(self):
        failure = subprocess.CalledProcessError(1, 'diskutil mount readOnly')
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value=self.remount_plan()),
              mock.patch.object(stage, 'verified_system_writable',
                                return_value={'CapacityFree': stage.volume.MIN_FREE + 1000}),
              mock.patch.object(stage, 'system_mount_state',
                                return_value=({}, True)),
              mock.patch.object(stage.subprocess, 'run'),
              mock.patch.object(stage, 'remount_system_read_only', side_effect=failure),
              mock.patch.object(stage, 'stage')):
            with self.assertRaisesRegex(RuntimeError, 'failed to restore'):
                stage.stage_with_remount()

    def test_remount_preflight_rejects_without_mounting(self):
        plan = self.remount_plan()
        plan['source_handoff_verified'] = False
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value=plan),
              mock.patch.object(stage.subprocess, 'run') as mount):
            with self.assertRaisesRegex(ValueError, 'preflight'):
                stage.stage_with_remount()
            mount.assert_not_called()

    def test_restore_read_only_requires_verified_stage(self):
        plan = dict(target_system_writable=True, stage_receipts='partial',
                    assets=[{'target_status': 'verified'}])
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', return_value=plan),
              mock.patch.object(stage.subprocess, 'run') as mount):
            with self.assertRaisesRegex(ValueError, 'verified staged runtime'):
                stage.restore_staged_system_read_only()
            mount.assert_not_called()

    def test_restore_read_only_verifies_mount_and_receipt(self):
        before = dict(target_system_writable=True, stage_receipts='verified',
                      assets=[{'target_status': 'verified'}])
        after = dict(before, target_system_writable=False)
        with (mock.patch.object(stage.os, 'geteuid', return_value=0),
              mock.patch.object(stage, 'inspect', side_effect=[before, after]),
              mock.patch.object(stage.volume, 'expected_volume',
                                return_value={'DeviceIdentifier': 'disk4s8'}),
              mock.patch.object(stage, 'verified_system_writable') as verify,
              mock.patch.object(stage.subprocess, 'run') as mount):
            self.assertEqual(stage.restore_staged_system_read_only(), after)
            self.assertEqual([call.args[0] for call in mount.call_args_list], [
                ['/usr/sbin/diskutil', 'unmount', str(stage.runtime.STUB)],
                ['/usr/sbin/diskutil', 'mount', 'readOnly', 'disk4s8']])
            self.assertEqual([call.args[0] for call in verify.call_args_list],
                             [True, False])

    def test_read_only_mount_failure_restores_access_to_same_device(self):
        failure = subprocess.CalledProcessError(1, 'diskutil mount readOnly')
        with (mock.patch.object(stage.volume, 'expected_volume',
                                return_value={'DeviceIdentifier': 'disk4s8'}),
              mock.patch.object(stage, 'verified_system_writable') as verify,
              mock.patch.object(stage.subprocess, 'run',
                                side_effect=[None, failure, None]) as mount):
            with self.assertRaises(subprocess.CalledProcessError):
                stage.remount_system_read_only()
            self.assertEqual([call.args[0] for call in mount.call_args_list], [
                ['/usr/sbin/diskutil', 'unmount', str(stage.runtime.STUB)],
                ['/usr/sbin/diskutil', 'mount', 'readOnly', 'disk4s8'],
                ['/usr/sbin/diskutil', 'mount', 'disk4s8']])
            verify.assert_called_once_with(True)


if __name__ == '__main__':
    unittest.main()
