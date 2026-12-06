#!/usr/bin/env python3
"""Offline checks for the generated, read-only Recovery shortcut."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_physical_recovery_payload as stage


RECEIPT = '1' * 64
HELPER = '2' * 64
TOOL = '3' * 64
PAYLOAD = stage.payload_name('1316C8CD-A918-3136-BBD7-585213331127')


class RecoveryShortcutTests(unittest.TestCase):
    def test_script_is_syntax_valid_and_only_has_read_only_actions(self):
        script = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL).decode('ascii')
        self.assertIn("payload=$data/" + PAYLOAD, script)
        self.assertIn('RDXNU_CHECK pairing=', script)
        self.assertIn('sip_fs_bit_0x2=', script)
        self.assertIn('physical_recovery.sh\" inspect', script)
        self.assertIn('/usr/bin/bputil -d -v', script)
        self.assertNotIn('/usr/bin/bputil -n', script)
        self.assertNotIn('physical_recovery.sh\" configure', script)
        self.assertNotIn('prepare-restore', script)
        self.assertNotIn('kmutil ', script)
        self.assertNotIn('diskutil mount', script)
        completed = subprocess.run(['/bin/sh', '-n'], input=script,
                                   text=True, capture_output=True)
        self.assertEqual(completed.returncode, 0, completed.stderr)

    def test_bputil_failure_reports_error_with_unset_variable_guard(self):
        script = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL).decode('ascii')
        preamble = script[:script.index('data=$(')]
        start = script.index('if policy=$(')
        end = script.index("printf '%s\\n' \"$policy\" | /usr/bin/grep", start)
        policy_block = script[start:end]
        bputil = "/usr/bin/bputil -d -v '" + stage.volume.TEST_GROUP + "'"
        self.assertIn(bputil, policy_block)
        policy_block = policy_block.replace(bputil, 'failed_policy', 1)
        for output, body in (
            ('bputil says unavailable', "printf 'bputil says unavailable\\n' >&2; return 7"),
            ('', 'return 7'),
        ):
            with self.subTest(output=output):
                command = (preamble + 'failed_policy() { ' + body + '; }\n' +
                           policy_block + "printf 'continued\\n'\n")
                completed = subprocess.run(['/bin/sh'], input=command, text=True,
                                           capture_output=True)
                self.assertEqual(completed.returncode, 2, completed.stderr)
                self.assertIn(output, completed.stdout)
                self.assertIn('RDXNU_CHECK_FAIL Policy display failed', completed.stderr)
                self.assertNotIn('continued', completed.stdout)
                self.assertNotIn('unbound', completed.stderr.lower())

    def test_short_command_requires_unique_named_data_mount(self):
        with tempfile.TemporaryDirectory() as directory:
            volumes = Path(directory)
            data = volumes / 'RDXNU-Test - Data'
            data.mkdir()
            with mock.patch.object(stage, 'VOLUMES', volumes):
                self.assertEqual(stage.shortcut_command(data),
                                 'sh /Volumes/RDXNU*Data/go')
                (volumes / 'RDXNU-Other Data').mkdir()
                with self.assertRaisesRegex(ValueError, 'not unique'):
                    stage.shortcut_command(data)

    def test_publish_is_exclusive_and_idempotent(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            expected = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL)
            self.assertEqual(stage.shortcut_state(data, expected), 'absent')
            self.assertEqual(stage.publish_shortcut(data, expected), 'published')
            self.assertEqual(stage.shortcut_state(data, expected), 'verified')
            self.assertEqual(stage.publish_shortcut(data, expected), 'verified')
            with self.assertRaisesRegex(ValueError, 'unexpected Recovery shortcut'):
                stage.publish_shortcut(data, b'changed')
            self.assertEqual((data / stage.SHORTCUT_NAME).read_bytes(), expected)

    def test_symlink_conflict_is_not_followed(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            outside = data / 'elsewhere'
            outside.write_text('leave me')
            (data / stage.SHORTCUT_NAME).symlink_to(outside)
            self.assertEqual(stage.shortcut_state(data, b'content'), 'conflict')
            with self.assertRaisesRegex(ValueError, 'unexpected Recovery shortcut'):
                stage.publish_shortcut(data, b'content')
            self.assertEqual(outside.read_text(), 'leave me')

    def test_explicit_shortcut_stage_handles_existing_frozen_payload(self):
        with tempfile.TemporaryDirectory() as directory:
            volumes = Path(directory)
            data = volumes / 'RDXNU-Test - Data'
            data.mkdir()
            gate = {'ready_for_controlled_physical_attempt': True,
                    'candidate_kernel_uuid': '1316C8CD-A918-3136-BBD7-585213331127'}
            receipt = {'kernel_uuid': gate['candidate_kernel_uuid'],
                       'files': {'physical_recovery.sh': {'sha256': HELPER},
                                 'sha256': {'sha256': TOOL}}}
            info = {'WritableVolume': True, 'APFSContainerReference': 'diskX'}
            with (mock.patch.object(stage, 'VOLUMES', volumes),
                  mock.patch.object(stage.boot, 'DATA', data),
                  mock.patch.object(stage.boot, 'inspect', return_value=gate),
                  mock.patch.object(stage.volume, 'container',
                                    return_value={'ContainerReference': 'diskX'}),
                  mock.patch.object(stage.volume, 'expected_volume', return_value=info),
                  mock.patch.object(stage, 'verify_frozen_payload',
                                    return_value=(receipt, RECEIPT))):
                first = stage.stage_shortcut(volumes / 'candidate')
                second = stage.stage_shortcut(volumes / 'candidate')
            self.assertEqual(first['typed_command'], 'sh /Volumes/RDXNU*Data/go')
            self.assertEqual(first['state'], 'verified')
            self.assertEqual(second, first)
            self.assertEqual((data / 'go').read_bytes(),
                             stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL))


if __name__ == '__main__':
    unittest.main()
