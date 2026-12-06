#!/usr/bin/env python3
"""Focused safety and interpretation checks for physical attempt collection."""

import errno
import json
import os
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
    @staticmethod
    def recovery_report(data, stamp='20261206T192500Z', pid='412', *, pairing='yes',
                        sip='no', inspect='pass', cache=None, access=None):
        report = data / f'.rdxnu-recovery-check.{stamp}.{pid}'
        body = (f'captured_utc={stamp}\npairing={pairing}\n'
                f'sip_fs_bit_0x2={sip}\nstaged_inspect={inspect}\n')
        if cache is not None:
            body += f'cache_restricted={cache}\naccess_gate={access}\n'
        report.write_text(body + 'arch_candidate_installed_by_go=no\n')
        report.chmod(0o644)
        return report

    @staticmethod
    def root_report_metadata(report):
        original = Path.lstat

        def lstat(path, *args, **kwargs):
            info = original(path, *args, **kwargs)
            if path != report:
                return info
            return SimpleNamespace(st_mode=info.st_mode, st_uid=0,
                                   st_nlink=info.st_nlink, st_size=info.st_size,
                                   st_dev=info.st_dev, st_ino=info.st_ino,
                                   st_mtime_ns=info.st_mtime_ns)

        return mock.patch.object(Path, 'lstat', autospec=True, side_effect=lstat)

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

    def test_recovery_report_missing_or_latest_verified(self):
        with tempfile.TemporaryDirectory() as temporary:
            data = Path(temporary)
            self.assertEqual(collector.recovery_check_state(data), {'state': 'missing'})
            old = self.recovery_report(data, '20261206T191000Z', '411', sip='no')
            os.utime(old, ns=(10, 10))
            latest = self.recovery_report(data, '20261206T192500Z', '412', sip='yes')
            with self.root_report_metadata(latest):
                report = collector.recovery_check_state(data)
            self.assertEqual(report['state'], 'verified')
            self.assertEqual(report['path'], str(latest))
            self.assertEqual(report['pairing'], 'yes')
            self.assertEqual(report['sip_fs_bit_0x2'], 'yes')
            self.assertEqual(report['staged_inspect'], 'pass')
            self.assertNotIn('cache_restricted', report)
            self.assertNotIn('access_gate', report)
            self.assertIs(report['arch_candidate_installed_by_go'], False)
            self.assertEqual(len(report['sha256']), 64)

    def test_recovery_report_v3_checks_cache_alternative_and_rejects_inconsistent_gate(self):
        with tempfile.TemporaryDirectory() as temporary:
            data = Path(temporary)
            report_file = self.recovery_report(data, cache='yes', access='yes')
            with self.root_report_metadata(report_file):
                report = collector.recovery_check_state(data)
            self.assertEqual(report['state'], 'verified')
            self.assertEqual(report['sip_fs_bit_0x2'], 'no')
            self.assertEqual(report['cache_restricted'], 'yes')
            self.assertEqual(report['access_gate'], 'yes')
            report_file = self.recovery_report(data, cache='no', access='yes')
            with self.root_report_metadata(report_file):
                self.assertEqual(collector.recovery_check_state(data)['state'],
                                 'unavailable')
            report_file = self.recovery_report(data, cache='yes', access=None)
            with self.root_report_metadata(report_file):
                self.assertEqual(collector.recovery_check_state(data)['state'],
                                 'unavailable')

    def test_recovery_report_rejects_symlink_oversize_and_bad_fields(self):
        with tempfile.TemporaryDirectory() as temporary:
            data = Path(temporary)
            outside = data / 'outside'
            outside.write_text('secret data')
            link = data / '.rdxnu-recovery-check.20261206T192500Z.413'
            link.symlink_to(outside)
            with mock.patch.object(collector.os, 'open') as open_file:
                self.assertEqual(collector.recovery_check_state(data)['state'],
                                 'unavailable')
                open_file.assert_not_called()
            link.unlink()
            report = self.recovery_report(data)
            report.write_bytes(b'A' * 257)
            with self.root_report_metadata(report):
                self.assertEqual(collector.recovery_check_state(data)['state'],
                                 'unavailable')
            report = self.recovery_report(data, pairing='maybe')
            with self.root_report_metadata(report):
                self.assertEqual(collector.recovery_check_state(data)['state'],
                                 'unavailable')
            report.unlink()
            report = self.recovery_report(data, stamp='20261306T192500Z')
            with self.root_report_metadata(report):
                self.assertEqual(collector.recovery_check_state(data)['state'],
                                 'unavailable')

    def test_recovery_report_freshness_is_separate_from_arch_boot_status(self):
        baseline = self.snapshot({'state': 'missing'})
        after = self.snapshot({'state': 'missing'}, at=300)
        after['recovery_check'] = {'state': 'verified', 'mtime_ns': 250,
                                   'pairing': 'yes', 'sip_fs_bit_0x2': 'yes'}
        comparison = collector.compare(baseline, after)
        self.assertTrue(comparison['recovery_check_new_since_baseline'])
        self.assertEqual(comparison['status_outcome'], 'pre_mount_outcome_unknown')

    def test_verified_revision_preferred_and_invalid_revision_fails_closed(self):
        with tempfile.TemporaryDirectory() as temporary:
            data = Path(temporary) / 'Data'
            data.mkdir()
            bundle = Path(temporary) / 'bundle'
            bundle.mkdir()
            (bundle / 'manifest.json').write_text('{}')
            kernel = '1316C8CD-A918-3136-BBD7-585213331127'
            helper = 'a' * 64
            revision = data / collector.stage.payload_name(kernel, helper)
            revision.mkdir()
            legacy = data / collector.stage.payload_name(kernel)
            candidate = {'path': str(bundle), 'kernel_uuid': kernel}
            plan = {'revision_payload_directory': str(revision),
                    'recovery_helper_sha256': helper}

            def verified(path, _candidate):
                return {'directory': str(path), 'verified': True,
                        'receipt_sha256': 'new' if path == revision else 'old',
                        'files': {}}

            with (mock.patch.object(collector.boot, 'DATA', data),
                  mock.patch.object(collector.boot, 'recovery_plan', return_value=plan),
                  mock.patch.object(collector, 'payload_at', side_effect=verified) as at):
                result = collector.payload_state(candidate)
            self.assertEqual(result['directory'], str(revision))
            at.assert_called_once_with(revision, candidate)

            def conflicting(path, _candidate):
                if path == revision:
                    return {'directory': str(path), 'verified': False,
                            'error': 'revision hash changed'}
                return verified(path, _candidate)

            with (mock.patch.object(collector.boot, 'DATA', data),
                  mock.patch.object(collector.boot, 'recovery_plan', return_value=plan),
                  mock.patch.object(collector, 'payload_at', side_effect=conflicting)):
                invalid = collector.payload_state(candidate)
            self.assertEqual(invalid['directory'], str(revision))
            self.assertFalse(invalid['verified'])
            self.assertEqual(invalid['error'], 'revision hash changed')
            revision.rmdir()
            with (mock.patch.object(collector.boot, 'DATA', data),
                  mock.patch.object(collector.boot, 'recovery_plan', return_value=plan),
                  mock.patch.object(collector, 'payload_at', side_effect=conflicting)):
                fallback = collector.payload_state(candidate)
            self.assertEqual(fallback['directory'], str(legacy))
            self.assertTrue(fallback['verified'])
            baseline = self.snapshot({'state': 'missing'})
            after = self.snapshot({'state': 'missing'}, at=300)
            after['payload'] = result
            self.assertTrue(collector.compare(baseline, after)['payload_changed_since_baseline'])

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
