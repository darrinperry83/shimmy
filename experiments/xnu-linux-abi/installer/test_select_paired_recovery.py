#!/usr/bin/env python3
"""Identity and authorization controls for temporary paired Recovery selection."""

import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import select_paired_recovery as paired


class PairedRecoverySelectionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        boot = root / paired.volume.TEST_GROUP / 'boot'
        boot.mkdir(parents=True)
        self.active = boot / 'active'
        self.active.write_text('a' * 96 + '\n')
        (boot / ('a' * 96)).mkdir()
        self.current = {
            'ContainerReference': 'disk4',
            'Volumes': [{'Roles': ['Preboot'], 'APFSVolumeUUID': 'PREBOOT-UUID'}],
        }
        self.target = {'APFSContainerReference': 'disk4', 'DeviceIdentifier': 'disk4s8'}
        self.preboot = {'VolumeUUID': 'PREBOOT-UUID',
                        'APFSContainerReference': 'disk4', 'MountPoint': str(root)}

    def test_default_inspection_reads_exact_registered_entry_without_selecting(self):
        with (mock.patch.object(paired.volume, 'container', return_value=self.current),
              mock.patch.object(paired.volume, 'expected_volume', return_value=self.target),
              mock.patch.object(paired.volume, 'diskutil', return_value=self.preboot),
              mock.patch.object(paired, 'protected', return_value=True),
              mock.patch.object(paired.subprocess, 'check_output',
                                return_value='/dev/disk4s1\n') as check,
              mock.patch.object(paired.subprocess, 'run') as run):
            plan = paired.inspect()
        self.assertEqual(plan['target_device'], '/dev/disk4s8')
        self.assertEqual(plan['selected_device'], '/dev/disk4s1')
        self.assertFalse(plan['test_selected'])
        self.assertTrue(plan['registered_entry_verified'])
        self.assertEqual(check.call_args.args[0], ['/usr/sbin/bless', '--getBoot'])
        run.assert_not_called()

    def test_missing_or_changed_active_preboot_entry_is_rejected(self):
        self.active.write_text('not-an-active-hash\n')
        with mock.patch.object(paired.volume, 'diskutil', return_value=self.preboot):
            with self.assertRaisesRegex(ValueError, 'verified active Preboot'):
                paired.preboot_entry(self.current)
        self.active.unlink()
        self.active.symlink_to('other')
        with mock.patch.object(paired.volume, 'diskutil', return_value=self.preboot):
            with self.assertRaisesRegex(ValueError, 'safe active Preboot'):
                paired.preboot_entry(self.current)

    def test_preboot_entry_requires_root_owned_unwritable_metadata(self):
        with mock.patch.object(paired.volume, 'diskutil', return_value=self.preboot):
            with self.assertRaisesRegex(ValueError, 'verified active Preboot'):
                paired.preboot_entry(self.current)
        self.assertTrue(paired.protected(SimpleNamespace(
            st_uid=0, st_mode=stat.S_IFREG | 0o644)))
        self.assertFalse(paired.protected(SimpleNamespace(
            st_uid=501, st_mode=stat.S_IFREG | 0o644)))
        self.assertFalse(paired.protected(SimpleNamespace(
            st_uid=0, st_mode=stat.S_IFREG | 0o664)))

    def test_other_container_or_device_is_rejected_before_selection(self):
        wrong = dict(self.target, APFSContainerReference='disk99')
        with (mock.patch.object(paired.volume, 'container', return_value=self.current),
              mock.patch.object(paired.volume, 'expected_volume', return_value=wrong),
              mock.patch.object(paired.subprocess, 'run') as run):
            with self.assertRaisesRegex(ValueError, 'outside the recorded'):
                paired.inspect()
            run.assert_not_called()

    def test_explicit_selection_uses_only_targeted_bless_then_verifies(self):
        plan = {'target_device': '/dev/disk4s8', 'selected_device': '/dev/disk4s1',
                'test_selected': False}
        completed = subprocess.CompletedProcess([], 0)
        with (mock.patch.object(paired, 'owner', return_value='dperry'),
              mock.patch('builtins.input', return_value='RECOVERY'),
              mock.patch.object(paired.getpass, 'getpass', return_value='password'),
              mock.patch.object(paired.subprocess, 'run', return_value=completed) as run,
              mock.patch.object(paired.subprocess, 'check_output',
                                return_value='/dev/disk4s8\n') as check):
            result = paired.select(plan)
        self.assertTrue(result['test_selected'])
        command = run.call_args.args[0]
        self.assertEqual(command, ['/usr/sbin/bless', '--setBoot', '--device',
                                   '/dev/disk4s8', '--user', 'dperry', '--stdinpass'])
        self.assertEqual(run.call_args.kwargs['input'], b'password')
        self.assertEqual(check.call_args.args[0], ['/usr/sbin/bless', '--getBoot'])
        self.assertNotIn('reboot', ' '.join(command).lower())

    def test_selection_failure_does_not_claim_target_selected(self):
        plan = {'target_device': '/dev/disk4s8', 'selected_device': '/dev/disk4s1',
                'test_selected': False}
        with (mock.patch.object(paired, 'owner', return_value='dperry'),
              mock.patch('builtins.input', return_value='RECOVERY'),
              mock.patch.object(paired.getpass, 'getpass', return_value='password'),
              mock.patch.object(paired.subprocess, 'run',
                                return_value=subprocess.CompletedProcess([], 1)),
              mock.patch.object(paired.subprocess, 'check_output',
                                return_value='/dev/disk4s1\n')):
            with self.assertRaisesRegex(ValueError, 'selection failed'):
                paired.select(plan)

    def test_nonowner_or_noninteractive_select_is_rejected(self):
        with (mock.patch.object(paired.os, 'geteuid', return_value=501),
              mock.patch.dict(os.environ, {'SUDO_USER': 'dperry', 'SUDO_UID': '501'}),
              mock.patch.object(paired.subprocess, 'run') as run):
            with self.assertRaises(PermissionError):
                paired.owner()
            run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
