#!/usr/bin/env python3
"""Identity and authorization checks for restoring normal Macintosh HD startup."""

import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import select_primary_startup as primary


class PrimaryStartupTests(unittest.TestCase):
    def setUp(self):
        self.container = {'ContainerReference': 'disk4'}
        self.members = [
            {'Role': 'System', 'DiskUUID': primary.PRIMARY_SYSTEM,
             'DeviceIdentifier': 'disk4s1'},
            {'Role': 'Data', 'DiskUUID': primary.volume.PRIMARY_GROUP,
             'DeviceIdentifier': 'disk4s5'},
        ]
        self.groups = {'Containers': [{
            'APFSContainerUUID': primary.volume.CONTAINER_UUID,
            'VolumeGroups': [{'APFSVolumeGroupUUID': primary.volume.PRIMARY_GROUP,
                              'Volumes': self.members}],
        }]}
        self.system = {
            'VolumeUUID': primary.PRIMARY_SYSTEM,
            'APFSVolumeGroupID': primary.volume.PRIMARY_GROUP,
            'APFSContainerReference': 'disk4',
            'DeviceIdentifier': 'disk4s1', 'FilesystemName': 'APFS',
        }
        self.booted = {
            'VolumeUUID': 'SNAPSHOT-UUID',
            'APFSVolumeGroupID': primary.volume.PRIMARY_GROUP,
            'APFSContainerReference': 'disk4',
            'DeviceIdentifier': 'disk4s1s1',
            'MountPoint': '/', 'APFSSnapshot': True,
        }

    def diskutil(self, *args):
        return {
            ('apfs', 'listVolumeGroups', '-plist'): self.groups,
            ('info', '-plist', primary.PRIMARY_SYSTEM): self.system,
            ('info', '-plist', '/'): self.booted,
        }[args]

    def test_inspect_derives_primary_device_and_does_not_select(self):
        with (mock.patch.object(primary.volume, 'container', return_value=self.container),
              mock.patch.object(primary.volume, 'diskutil', side_effect=self.diskutil),
              mock.patch.object(primary.subprocess, 'check_output',
                                return_value='/dev/disk4s8\n') as check,
              mock.patch.object(primary.subprocess, 'run') as run):
            plan = primary.inspect()
        self.assertEqual(plan['primary_device'], '/dev/disk4s1')
        self.assertEqual(plan['selected_device'], '/dev/disk4s8')
        self.assertFalse(plan['primary_selected'])
        self.assertEqual(check.call_args.args[0], ['/usr/sbin/bless', '--getBoot'])
        run.assert_not_called()

    def test_changed_system_identity_is_rejected_before_selection(self):
        self.system['VolumeUUID'] = 'OTHER-UUID'
        with (mock.patch.object(primary.volume, 'container', return_value=self.container),
              mock.patch.object(primary.volume, 'diskutil', side_effect=self.diskutil),
              mock.patch.object(primary.subprocess, 'run') as run):
            with self.assertRaisesRegex(ValueError, 'System volume'):
                primary.inspect()
            run.assert_not_called()

    def test_wrong_booted_snapshot_or_group_is_rejected(self):
        self.booted['DeviceIdentifier'] = 'disk4s8s1'
        with (mock.patch.object(primary.volume, 'container', return_value=self.container),
              mock.patch.object(primary.volume, 'diskutil', side_effect=self.diskutil)):
            with self.assertRaisesRegex(ValueError, 'running macOS'):
                primary.inspect()
        self.booted['DeviceIdentifier'] = 'disk4s1s1'
        self.members[0]['DiskUUID'] = 'OTHER-UUID'
        with (mock.patch.object(primary.volume, 'container', return_value=self.container),
              mock.patch.object(primary.volume, 'diskutil', side_effect=self.diskutil)):
            with self.assertRaisesRegex(ValueError, 'System/Data group'):
                primary.inspect()

    def test_explicit_select_uses_only_primary_bless_and_verifies(self):
        plan = {'primary_device': '/dev/disk4s1', 'selected_device': '/dev/disk4s8',
                'primary_selected': False}
        with (mock.patch.object(primary, 'owner', return_value='dperry'),
              mock.patch('builtins.input', return_value='MACOS'),
              mock.patch.object(primary.getpass, 'getpass', return_value='password'),
              mock.patch.object(primary.subprocess, 'run',
                                return_value=subprocess.CompletedProcess([], 0)) as run,
              mock.patch.object(primary.subprocess, 'check_output',
                                return_value='/dev/disk4s1\n')):
            result = primary.select(plan)
        self.assertTrue(result['primary_selected'])
        self.assertEqual(run.call_args.args[0],
                         ['/usr/sbin/bless', '--setBoot', '--device', '/dev/disk4s1',
                          '--user', 'dperry', '--stdinpass'])
        self.assertEqual(run.call_args.kwargs['input'], b'password')

    def test_failed_bless_never_claims_primary_selected(self):
        plan = {'primary_device': '/dev/disk4s1', 'selected_device': '/dev/disk4s8',
                'primary_selected': False}
        with (mock.patch.object(primary, 'owner', return_value='dperry'),
              mock.patch('builtins.input', return_value='MACOS'),
              mock.patch.object(primary.getpass, 'getpass', return_value='password'),
              mock.patch.object(primary.subprocess, 'run',
                                return_value=subprocess.CompletedProcess([], 1)),
              mock.patch.object(primary.subprocess, 'check_output',
                                return_value='/dev/disk4s8\n')):
            with self.assertRaisesRegex(ValueError, 'selection failed'):
                primary.select(plan)

    def test_nonowner_or_noninteractive_action_is_rejected(self):
        with (mock.patch.object(primary.os, 'geteuid', return_value=501),
              mock.patch.dict(os.environ, {'SUDO_USER': 'dperry', 'SUDO_UID': '501'}),
              mock.patch.object(primary.subprocess, 'run') as run):
            with self.assertRaises(PermissionError):
                primary.owner()
            run.assert_not_called()
        with (mock.patch.object(primary.os, 'geteuid', return_value=0),
              mock.patch.object(primary.sys.stdin, 'isatty', return_value=False),
              mock.patch.dict(os.environ, {'SUDO_USER': 'dperry', 'SUDO_UID': '501'})):
            with self.assertRaises(PermissionError):
                primary.owner()


if __name__ == '__main__':
    unittest.main()
