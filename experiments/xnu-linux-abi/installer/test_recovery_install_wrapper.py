"""Exercise the short Recovery install command without touching a real volume."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest
from unittest import mock

import recovery_install_wrapper as install
import stage_physical_recovery_payload as recovery


HELPER = 'a' * 64
PAYLOAD = 'rdxnu-arch-attempt-1316c8cd-a918-3136-bbd7-585213331127-h' + HELPER
RECEIPT = 'b' * 64
TOOL = 'c' * 64
GO = 'd' * 64


class RecoveryInstallWrapperTests(unittest.TestCase):
    def render(self):
        return install.wrapper_bytes(PAYLOAD, RECEIPT, HELPER, TOOL, GO).decode('ascii')

    def test_rendered_shell_is_syntactically_valid_and_pinned(self):
        script = self.render()
        checked = subprocess.run(['/bin/sh', '-n'], input=script, text=True,
                                 capture_output=True)
        self.assertEqual(checked.returncode, 0, checked.stderr)
        for required in (PAYLOAD, RECEIPT, HELPER, TOOL, GO,
                         install.volume.TEST_SYSTEM, install.volume.TEST_GROUP,
                         install.volume.CONTAINER_UUID):
            self.assertIn(required, script)
        self.assertIn('"$data/go"', script)
        self.assertIn('"$payload/physical_recovery.sh" prepare-restore', script)
        self.assertIn('"$payload/physical_recovery.sh" configure', script)
        self.assertLess(script.index('IFS= read -r answer </dev/tty'),
                        script.index('"$payload/physical_recovery.sh" prepare-restore'))
        self.assertNotIn('bputil -n', script)
        self.assertNotIn('bless', script)
        self.assertNotIn('reboot', script)

    def test_unsafe_inputs_fail_before_rendering(self):
        good = (PAYLOAD, RECEIPT, HELPER, TOOL, GO)
        for index, bad in ((0, PAYLOAD + ';reboot'),
                           (0, PAYLOAD[:-64] + 'e' * 64),
                           (0, 'rdxnu-arch-attempt-not-a-uuid-h' + HELPER),
                           (1, 'f' * 63),
                           (2, 'A' * 64),
                           (3, 'g' * 64),
                           (4, 'h' * 64 + '$(id)')):
            with self.subTest(index=index, bad=bad):
                args = list(good)
                args[index] = bad
                with self.assertRaises(ValueError):
                    install.wrapper_bytes(*args)

    def run_tail(self, output, *, go_exit=0, answer='ARCH', fail_action=''):
        """Run the actual generated control flow with disposable fake commands.

        Metadata and hash checks are handled elsewhere by the staging verifier;
        this tests only the go/confirmation/configure decision sequence.
        """
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            payload = root / 'payload'
            payload.mkdir()
            go = root / 'go'
            go.write_text('#!/bin/sh\nprintf "%s\\n" "$GO_OUTPUT"\nexit "$GO_EXIT"\n')
            helper = payload / 'physical_recovery.sh'
            helper.write_text('#!/bin/sh\nprintf "%s\\n" "$1" >> "$ACTION_LOG"\n'
                              '[ "$1" != "$FAIL_ACTION" ]\n')
            answer_file = root / 'answer'
            answer_file.write_text(answer + '\n')
            log = root / 'actions'
            script = self.render()
            start = script.index("verify_pins\nprintf '%s\\n' 'Checking paired Recovery")
            tail = script[start:].replace('IFS= read -r answer </dev/tty',
                                            'IFS= read -r answer < "$answer_file"')
            preamble = ('set -eu\n'
                        'fail() { printf "RDXNU_INSTALL_FAIL %s\\n" "$*" >&2; exit 2; }\n'
                        'verify_pins() { :; }\n'
                        'data=' + shlex.quote(str(root)) + '\n'
                        'payload=' + shlex.quote(str(payload)) + '\n'
                        'answer_file=' + shlex.quote(str(answer_file)) + '\n')
            env = os.environ.copy()
            env.update(GO_OUTPUT=output, GO_EXIT=str(go_exit),
                       ACTION_LOG=str(log), FAIL_ACTION=fail_action)
            done = subprocess.run(['/bin/sh'], input=preamble + tail,
                                  text=True, capture_output=True, env=env)
            return done, log.read_text().splitlines() if log.exists() else []

    def test_success_requires_matching_go_and_interactive_confirmation(self):
        good = ('RDXNU_CHECK diagnostic_only=1 arch_candidate_installed_by_go=0\n'
                'RDXNU_CHECK pairing=yes sip_fs_bit_0x2=no\n'
                'RDXNU_CHECK staged_inspect=pass configure_not_run=1\n'
                'RDXNU_CHECK cache_restricted=yes access_gate=yes')
        result, actions = self.run_tail(good)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(actions, ['prepare-restore', 'configure'])
        self.assertIn('RDXNU_INSTALL configured=1 physical_boot_proven=0', result.stdout)
        for output, go_exit, answer in (
            (good, 3, 'ARCH'),
            (good.replace('pairing=yes', 'pairing=no'), 0, 'ARCH'),
            (good.replace('access_gate=yes', 'access_gate=no'), 0, 'ARCH'),
            (good.replace('cache_restricted=yes', 'cache_restricted=no'), 0, 'ARCH'),
            (good.replace('staged_inspect=pass', 'staged_inspect=fail'), 0, 'ARCH'),
            (good, 0, 'NO'),
        ):
            with self.subTest(output=output, go_exit=go_exit, answer=answer):
                result, actions = self.run_tail(output, go_exit=go_exit, answer=answer)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(actions, [])
                self.assertNotIn('configured=1', result.stdout)

    def test_failed_restore_or_configure_cannot_report_success(self):
        good = ('RDXNU_CHECK pairing=yes sip_fs_bit_0x2=yes\n'
                'RDXNU_CHECK staged_inspect=pass configure_not_run=1\n'
                'RDXNU_CHECK cache_restricted=no access_gate=yes')
        for failed, expected in (('prepare-restore', ['prepare-restore']),
                                 ('configure', ['prepare-restore', 'configure'])):
            with self.subTest(failed=failed):
                result, actions = self.run_tail(good, fail_action=failed)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(actions, expected)
                self.assertNotIn('configured=1', result.stdout)

    def test_install_state_rejects_conflicts_and_symlinks(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            expected = b'installed script'
            self.assertEqual(install.install_state(data, expected), 'absent')
            (data / install.INSTALL_NAME).symlink_to(data / 'elsewhere')
            self.assertEqual(install.install_state(data, expected), 'conflict')
            (data / install.INSTALL_NAME).unlink()
            (data / install.INSTALL_NAME).write_bytes(expected)
            self.assertEqual(install.install_state(data, expected), 'conflict')

    def test_atomic_publish_is_exclusive_and_rolls_back_failed_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            expected = b'#!/bin/sh\nexit 0\n'

            # The actual root ownership check is exercised by install_state;
            # this disposable directory belongs to the unprivileged test user.
            def fake_state(root, content):
                path = root / install.INSTALL_NAME
                if not path.exists():
                    return 'absent'
                return 'verified' if path.read_bytes() == content else 'conflict'

            with mock.patch.object(install, 'install_state', side_effect=fake_state), \
                    mock.patch.object(install.os, 'fchown'):
                state, identity = install._publish_bytes(data, expected)
                self.assertEqual(state, 'published')
                metadata = (data / install.INSTALL_NAME).stat()
                self.assertEqual(identity, (metadata.st_dev, metadata.st_ino))
                self.assertEqual(install._publish_bytes(data, expected), ('verified', None))
                with self.assertRaisesRegex(ValueError, 'already exists'):
                    install._publish_bytes(data, b'different')
                self.assertEqual([item.name for item in data.iterdir()],
                                 [install.INSTALL_NAME])

            (data / install.INSTALL_NAME).unlink()
            with mock.patch.object(install, 'install_state',
                                   side_effect=['absent', 'absent', 'conflict']), \
                    mock.patch.object(install.os, 'fchown'):
                with self.assertRaisesRegex(ValueError, 'failed verification'):
                    install._publish_bytes(data, expected)
            self.assertEqual(list(data.iterdir()), [])

    def test_publication_requires_root_before_any_volume_check(self):
        with mock.patch.object(install.os, 'geteuid', return_value=501), \
                mock.patch.object(install, 'inspect') as plan:
            with self.assertRaises(PermissionError):
                install.publish('/some/candidate')
            plan.assert_not_called()

    def test_plan_requires_exact_v3_go_and_test_data_container(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory) / 'RDXNU-Test - Data'
            data.mkdir()
            (data / 'go').write_bytes(b'v3 go')
            gate = {
                'ready_for_controlled_physical_attempt': True,
                'candidate_kernel_uuid': '1316C8CD-A918-3136-BBD7-585213331127',
                'recovery_payload_plan': {'recovery_helper_sha256': HELPER},
            }
            receipt = {'files': {'physical_recovery.sh': {'sha256': HELPER},
                                 'sha256': {'sha256': TOOL}}}
            real_stat = Path.stat

            def stat_for_go(path, *args, **kwargs):
                metadata = real_stat(path, *args, **kwargs)
                return mock.Mock(st_uid=0) if path == data / 'go' else metadata

            with (mock.patch.object(install.boot, 'DATA', data),
                  mock.patch.object(install.boot, 'inspect', return_value=gate),
                  mock.patch.object(install.volume, 'container',
                                    return_value={'ContainerReference': 'diskX'}),
                  mock.patch.object(install.volume, 'expected_volume',
                                    return_value={'WritableVolume': True,
                                                  'APFSContainerReference': 'diskX'}),
                  mock.patch.object(recovery, 'verify_frozen_payload',
                                    return_value=(receipt, RECEIPT)),
                  mock.patch.object(recovery, 'shortcut_bytes', return_value=b'v3 go') as go_bytes,
                  mock.patch.object(recovery, 'shortcut_state', return_value='verified') as go_state,
                  mock.patch.object(recovery, 'shortcut_command',
                                    return_value='sh /Volumes/RDXNU*Data/go'),
                  mock.patch.object(Path, 'stat', stat_for_go)):
                plan, expected = install.inspect(data / 'candidate')
                self.assertEqual(plan['state'], 'absent')
                self.assertEqual(plan['install_command'], 'sh /Volumes/RDXNU*Data/install')
                self.assertEqual(plan['go_sha256'],
                                 install.hashlib.sha256(b'v3 go').hexdigest())
                self.assertEqual(expected, install.wrapper_bytes(PAYLOAD, RECEIPT,
                                                                 HELPER, TOOL,
                                                                 plan['go_sha256']))
                self.assertEqual(go_bytes.call_args.kwargs['version'], 3)
                go_state.return_value = 'conflict'
                with self.assertRaisesRegex(ValueError, 'exact root-owned v3'):
                    install.inspect(data / 'candidate')


if __name__ == '__main__':
    unittest.main()
