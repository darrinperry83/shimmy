"""Focused checks for the isolated, current-candidate Recovery SSV probe."""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from unittest import mock

import recovery_ssv_probe as probe


GO = 'a' * 64
INSTALL = 'b' * 64
TOOL = 'c' * 64
PAYLOAD = ('rdxnu-arch-attempt-1316c8cd-a918-3136-bbd7-585213331127-h'
           + 'd' * 64)


def policy(*, sip1='enabled', coih=probe.EXPECTED_COIH):
    line = ('Signed System Volume Status: Enabled (sip1): absent'
            if sip1 == 'enabled' else
            'Signed System Volume Status: Disabled (sip1): 1')
    return '\n'.join((
        'OS environment: one true recoveryOS',
        'OS Pairing Status: Paired',
        'Security Mode: Permissive (smb0 && smb1): 1',
        'CustomKC or fuOS Image4 Hash (coih): ' + coih,
        line,
    )) + '\n'


class RecoverySSVProbeTests(unittest.TestCase):
    def render(self):
        return probe.script_bytes(GO, INSTALL, TOOL, PAYLOAD).decode('ascii')

    def test_render_is_syntactically_valid_and_binds_only_test_group(self):
        script = self.render()
        result = subprocess.run(['/bin/sh', '-n'], input=script, text=True,
                                capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        for value in (probe.volume.TEST_GROUP, probe.volume.TEST_SYSTEM,
                      probe.volume.CONTAINER_UUID, probe.EXPECTED_COIH,
                      GO, INSTALL, TOOL, PAYLOAD):
            self.assertIn(value, script)
        self.assertEqual(script.count("/usr/bin/bputil -s -v '"), 1)
        self.assertLess(script.index('IFS= read -r answer </dev/tty'),
                        script.index("/usr/bin/bputil -s -v '"))
        for forbidden in ('csrutil disable', 'bputil -n', 'bless --',
                          'kmutil configure-boot', 'nvram ',
                          'shutdown -', '--setBoot'):
            self.assertNotIn(forbidden, script)
        self.assertIsNone(re.search(
            r'(?m)^[ \t]*(?:/[^ \t]*/)?(?:reboot|shutdown|nvram|csrutil|'
            r'bless|kmutil)\b', script))

    def test_bad_pins_and_policy_output_fail_closed(self):
        good = (GO, INSTALL, TOOL, PAYLOAD)
        for index, bad in ((0, 'z' * 64), (1, 'b' * 63),
                           (2, 'C' * 64), (3, PAYLOAD + ';reboot')):
            args = list(good)
            args[index] = bad
            with self.subTest(index=index):
                with self.assertRaises(ValueError):
                    probe.script_bytes(*args)
        self.assertEqual(probe.policy_state(policy()),
                         (probe.EXPECTED_COIH, 'enabled'))
        self.assertEqual(probe.policy_state(policy(sip1='disabled')),
                         (probe.EXPECTED_COIH, 'disabled'))
        for invalid in (
                policy().replace('(sip1): absent', '(sip1): 1'),
                policy() + policy(),
                policy().replace(probe.EXPECTED_COIH, 'absent')):
            with self.subTest(invalid=invalid):
                with self.assertRaises(ValueError):
                    probe.policy_state(invalid)

    def run_policy_tail(self, before, after, *, answer='SSV'):
        """Exercise the actual generated bputil/confirmation control flow."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            current = root / 'policy'
            next_policy = root / 'after'
            calls = root / 'calls'
            answer_file = root / 'answer'
            current.write_text(before)
            next_policy.write_text(after)
            answer_file.write_text(answer + '\n')
            fake = root / 'bputil'
            fake.write_text(
                '#!/bin/sh\n'
                'if [ "$1" = -d ]; then /bin/cat "$POLICY_FILE"; exit; fi\n'
                'if [ "$1" = -s ]; then\n'
                '  printf "change\\n" >> "$CALLS"\n'
                '  /bin/cp "$NEXT_POLICY" "$POLICY_FILE"\n'
                '  exit\n'
                'fi\n'
                'exit 5\n')
            fake.chmod(0o755)
            script = self.render()
            tail = script[script.index('policy_ok() {'):]
            tail = tail.replace('/usr/bin/bputil', str(fake))
            tail = tail.replace('IFS= read -r answer </dev/tty',
                                'IFS= read -r answer < "$ANSWER_FILE"')
            preamble = (
                'set -eu\n'
                'fail() { printf "RDXNU_SSV_FAIL %s\\n" "$*" >&2; exit 2; }\n'
                'verify_pins() { :; }\n')
            env = os.environ.copy()
            env.update(POLICY_FILE=str(current), NEXT_POLICY=str(next_policy),
                       CALLS=str(calls), ANSWER_FILE=str(answer_file))
            result = subprocess.run(['/bin/sh'], input=preamble + tail, text=True,
                                    capture_output=True, env=env)
            return result, calls.read_text().splitlines() if calls.exists() else []

    def test_only_confirmed_matching_policy_changes_sip1(self):
        before = policy()
        after = policy(sip1='disabled')
        success, calls = self.run_policy_tail(before, after)
        self.assertEqual(success.returncode, 0, success.stderr)
        self.assertEqual(calls, ['change'])
        self.assertIn('RDXNU_SSV sip1=disabled coih=verified changed=1',
                      success.stdout)
        for current, new, answer, expected_calls in (
                (before, after, 'NO', []),
                (before.replace('Paired', 'Not Paired'), after, 'SSV', []),
                (before.replace('Permissive', 'Full'), after, 'SSV', []),
                (before.replace(probe.EXPECTED_COIH, 'A' * 96),
                 after, 'SSV', []),
                (before, before, 'SSV', ['change']),
                (before, after.replace(probe.EXPECTED_COIH, 'A' * 96),
                 'SSV', ['change'])):
            with self.subTest(answer=answer, current=current, new=new):
                result, actual_calls = self.run_policy_tail(
                    current, new, answer=answer)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(actual_calls, expected_calls)
                self.assertNotIn('coih=verified changed=1', result.stdout)

    def test_already_disabled_is_verified_without_policy_write(self):
        result, calls = self.run_policy_tail(
            policy(sip1='disabled'), policy(sip1='disabled'), answer='NO')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, [])
        self.assertIn('RDXNU_SSV sip1=disabled coih=verified changed=0',
                      result.stdout)

    def test_publish_requires_root_before_any_inspection(self):
        with (mock.patch.object(probe.os, 'geteuid', return_value=501),
              mock.patch.object(probe, 'inspect') as inspect):
            with self.assertRaises(PermissionError):
                probe.publish()
            inspect.assert_not_called()

    def test_existing_conflict_is_never_overwritten(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            existing = data / probe.NAME
            existing.write_text('unrelated')
            self.assertEqual(probe.state(data, b'expected'), 'conflict')
            existing.unlink()
            existing.symlink_to(data / 'outside')
            self.assertEqual(probe.state(data, b'expected'), 'conflict')

    def test_publish_refuses_conflict_before_opening_data_directory(self):
        with (mock.patch.object(probe.os, 'geteuid', return_value=0),
              mock.patch.object(probe, 'inspect',
                                return_value=({'state': 'conflict'}, b'expected')),
              mock.patch.object(probe.os, 'open') as opened):
            with self.assertRaisesRegex(ValueError, 'already exists'):
                probe.publish()
            opened.assert_not_called()


if __name__ == '__main__':
    unittest.main()
