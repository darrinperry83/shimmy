#!/usr/bin/env python3
"""Focused safety and interpretation checks for physical attempt collection."""

import errno
import json
from pathlib import Path
import stat
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import collect_physical_attempt as collector


class PhysicalAttemptTests(unittest.TestCase):
    def snapshot(self, status, *, at=200):
        target = {key: key for key in (
            'model', 'build', 'container_uuid', 'primary_group_uuid',
            'test_group_uuid', 'test_system_uuid', 'test_data_uuid',
            'arch_root_uuid')}
        return {'schema': 1, 'captured_at_ns': at, 'target': target,
                'candidate': {'kernel_uuid': 'candidate'},
                'boot_status': status, 'arch_root': {'verified': True},
                'payload': {'receipt_sha256': 'receipt', 'files': {}},
                'boot_policy': {'state': 'unavailable_requires_root'},
                'panic_reports': []}

    def test_missing_and_unchanged_status_remain_pre_mount_unknown(self):
        baseline = self.snapshot({'state': 'missing'})
        after = self.snapshot({'state': 'missing'}, at=300)
        self.assertEqual(collector.compare(baseline, after)['status_outcome'],
                         'pre_mount_outcome_unknown')
        stale = {'state': 'present', 'mtime_ns': 100, 'sha256': 'old',
                 'value': 'arch-root-verified'}
        baseline = self.snapshot(stale)
        after = self.snapshot(dict(stale), at=300)
        self.assertEqual(collector.compare(baseline, after)['status_outcome'],
                         'pre_mount_outcome_unknown')

    def test_fresh_status_proves_only_post_mount_milestone(self):
        baseline = self.snapshot({'state': 'missing'})
        after = self.snapshot({'state': 'present', 'mtime_ns': 250,
                               'sha256': 'new', 'value': 'systemd-spawned',
                               'regular_file_verified': True, 'owner_uid': 0,
                               'mode': '0o600'}, at=300)
        report = collector.compare(baseline, after)
        self.assertEqual(report['status_outcome'], 'fresh_arch_root_status_observed')
        self.assertIn('does not prove full systemd boot', report['status_note'])

    def test_fresh_unreadable_root_status_keeps_metadata_without_claiming_value(self):
        metadata = SimpleNamespace(st_mode=stat.S_IFREG | 0o600, st_uid=0,
                                   st_mtime_ns=250, st_size=19)
        denied = PermissionError(errno.EACCES, 'Permission denied')
        with (mock.patch.object(collector, 'STATUS', Path('/synthetic/status')),
              mock.patch.object(collector, 'safe_regular', return_value=metadata),
              mock.patch.object(Path, 'read_bytes', side_effect=denied)):
            status = collector.status_state()
        self.assertEqual(status['state'], 'unreadable_requires_root')
        self.assertEqual(status['owner_uid'], 0)
        self.assertEqual(status['mode'], '0o600')
        self.assertEqual(status['mtime_ns'], 250)
        self.assertEqual(status['size'], 19)
        baseline = self.snapshot({'state': 'missing'})
        after = self.snapshot(status, at=300)
        report = collector.compare(baseline, after)
        self.assertEqual(report['status_outcome'],
                         'fresh_arch_root_status_metadata_observed')
        self.assertFalse(report['status_value_readable'])
        self.assertIn('milestone value requires root', report['status_note'])

    def test_reboot_device_number_can_change_but_volume_uuid_cannot(self):
        baseline = self.snapshot({'state': 'missing'})
        after = self.snapshot({'state': 'missing'}, at=300)
        baseline['target']['arch_root_device'] = 'disk4s9'
        after['target']['arch_root_device'] = 'disk7s9'
        self.assertEqual(collector.compare(baseline, after)['status_outcome'],
                         'pre_mount_outcome_unknown')
        after['target']['arch_root_uuid'] = 'different'
        with self.assertRaisesRegex(ValueError, 'different Mac, volume, or candidate'):
            collector.compare(baseline, after)

    def test_policy_without_root_never_calls_bputil(self):
        with (mock.patch.object(collector.os, 'geteuid', return_value=501),
              mock.patch.object(collector.subprocess, 'run') as run):
            self.assertEqual(collector.policy_state()['state'],
                             'unavailable_requires_root')
            run.assert_not_called()

    def test_panic_scan_ignores_unrelated_diagnostics(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / 'panic-full-1.ips').write_text('panic(cpu 0): test\n')
            (folder / 'PrivateApp_1.ips').write_text('unrelated content')
            with mock.patch.object(collector, 'PANIC_DIRECTORY', folder):
                found = collector.panic_reports(collector.time.time_ns(), 0)
            self.assertEqual(len(found), 1)
            self.assertEqual(Path(found[0]['path']).name, 'panic-full-1.ips')
            self.assertEqual(found[0]['summary'], 'panic(cpu 0): test')

    def test_baseline_requires_all_verified_and_is_exclusive(self):
        snapshot = self.snapshot({'state': 'missing'})
        snapshot['target']['test_system_read_only'] = True
        snapshot['arch_root'] = {'verified': True}
        snapshot['payload'] = {'verified': False}
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'physical-attempt-baseline.json'
            with (mock.patch.object(collector, 'BASELINE', path),
                  mock.patch.object(collector.stage, 'inspect', return_value={
                      'payload_state': 'verified',
                      'ready_for_controlled_physical_attempt': True}) as inspect):
                with self.assertRaisesRegex(ValueError, 'verified staged payload'):
                    collector.write_baseline(snapshot)
                inspect.assert_not_called()
                snapshot['payload']['verified'] = True
                snapshot['candidate']['path'] = '/fake/candidate'
                collector.write_baseline(snapshot)
                self.assertEqual(json.loads(path.read_text()), snapshot)
                with self.assertRaises(FileExistsError):
                    collector.write_baseline(snapshot)


if __name__ == '__main__':
    unittest.main()
