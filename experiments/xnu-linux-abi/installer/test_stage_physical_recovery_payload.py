#!/usr/bin/env python3
"""Focused checks for exclusive, gated Recovery payload staging."""

from pathlib import Path
import hashlib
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

    def test_payload_name_uses_only_kernel_uuid(self):
        self.assertEqual(payload.payload_name('1316C8CD-A918-3136-BBD7-585213331127'),
                         'rdxnu-arch-attempt-1316c8cd-a918-3136-bbd7-585213331127')
        with self.assertRaises(ValueError):
            payload.payload_name('../Macintosh HD')

    def test_printed_recovery_commands_stop_at_read_only_policy_inspection(self):
        commands = payload.command_text(Path('/Volumes/RDXNU-Test - Data/payload'))
        self.assertIn(' inspect', commands['inspect'])
        self.assertIn('bputil -d -v', commands['display_test_group_policy'])
        self.assertNotIn('configure', commands['inspect'])
        self.assertFalse(any('bputil -n' in value for value in commands.values()))
        self.assertFalse(any('prepare-restore' in value for value in commands.values()))


if __name__ == '__main__':
    unittest.main()
