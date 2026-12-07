"""Offline checks for the separate, guarded console/root diagnostic payload."""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

import stage_console_root_diagnostic as diag


def policy(coih=diag.ARCH_COIH, *, paired=True, permissive=True):
    return '\n'.join((
        'OS environment: one true recoveryOS',
        'OS Pairing Status: ' + ('Paired' if paired else 'Not Paired'),
        'Security Mode: ' + ('Permissive' if permissive else 'Full') +
        ' (smb0 && smb1): 1',
        'CustomKC or fuOS Image4 Hash (coih): ' + coih,
    )) + '\n'


class StageConsoleRootDiagnosticTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = {
            name: {'size': 123, 'sha256':
                   (diag.COLLECTION_SHA256 if name == 'console-root-diagnostic.kc'
                    else diag.SHA_TOOL_SHA256 if name == 'sha256'
                    else hashlib.sha256(name.encode()).hexdigest()),
                   'mode': oct(mode)}
            for name, mode in diag.FILES.items()
            if name != 'payload-receipt.json'
        }
        cls.receipt = (json.dumps({
            'state': 'staged-diagnostic-only',
            'kernel_uuid': diag.KERNEL_UUID,
            'collection_sha256': diag.COLLECTION_SHA256,
            'arch_coih_before_diagnostic': diag.ARCH_COIH,
            'physical_boot_observed': False,
            'arch_boot_proven': False,
        }) + '\n').encode()
        cls.expected = diag.command_bytes(
            cls.files, hashlib.sha256(cls.receipt).hexdigest())

    def test_real_candidate_receipts_when_available(self):
        if not diag.SOURCE.is_dir() or not diag.boot.SHA_HELPER.is_file():
            self.skipTest('physical diagnostic build or SHA helper is not present')
        _, files, receipt = diag.source_inventory()
        self.assertEqual(files['console-root-diagnostic.kc']['sha256'],
                         diag.COLLECTION_SHA256)
        self.assertEqual(files['sha256']['sha256'], diag.SHA_TOOL_SHA256)
        self.assertEqual(json.loads(receipt)['kernel_uuid'], diag.KERNEL_UUID)

    def test_generated_command_is_exact_and_shell_valid(self):
        receipt = json.loads(self.receipt)
        self.assertEqual(receipt['state'], 'staged-diagnostic-only')
        self.assertEqual(receipt['kernel_uuid'], diag.KERNEL_UUID)
        self.assertEqual(receipt['collection_sha256'], diag.COLLECTION_SHA256)
        self.assertEqual(receipt['arch_coih_before_diagnostic'], diag.ARCH_COIH)
        self.assertFalse(receipt['physical_boot_observed'])
        self.assertFalse(receipt['arch_boot_proven'])
        script = self.expected.decode('ascii')
        syntax = subprocess.run(['/bin/sh', '-n'], input=script, text=True,
                                capture_output=True)
        self.assertEqual(syntax.returncode, 0, syntax.stderr)
        for pin in (diag.volume.MODEL, diag.volume.TEST_GROUP,
                    diag.volume.TEST_SYSTEM, diag.volume.CONTAINER_UUID,
                    diag.KERNEL_UUID, diag.COLLECTION_SHA256, diag.ARCH_COIH,
                    hashlib.sha256(self.receipt).hexdigest()):
            self.assertIn(pin, script)
        self.assertEqual(script.count('/usr/bin/kmutil configure-boot'), 1)
        self.assertIn('/usr/sbin/diskutil mount readOnly "$system_device"', script)
        self.assertIn('/usr/sbin/diskutil mount "$preboot_device"', script)
        self.assertEqual(script.count('/usr/sbin/diskutil mount '), 2)
        self.assertLess(script.index('Containers.0.APFSContainerUUID'),
                        script.index('diskutil mount readOnly'))
        self.assertLess(script.index('system_device=$(field "$system_info" DeviceIdentifier)'),
                        script.index('diskutil mount readOnly "$system_device"'))
        self.assertLess(script.index('valid_device "$system_device"'),
                        script.index('diskutil mount readOnly "$system_device"'))
        self.assertLess(script.index('preboot_device=$(field "$preboot_info" DeviceIdentifier)'),
                        script.index('diskutil mount "$preboot_device"'))
        self.assertLess(script.index('valid_device "$preboot_device"'),
                        script.index('diskutil mount "$preboot_device"'))
        self.assertLess(script.index('Wrong System UUID after mount'),
                        script.index('diskutil mount "$preboot_device"'))
        self.assertLess(script.index('Preboot mount identity changed'),
                        script.index('IFS= read -r answer </dev/tty'))
        self.assertIn('Wrong System container after mount', script)
        self.assertIn('Preboot container changed after mount', script)
        self.assertIn('System device changed after mount', script)
        self.assertIn('Preboot device changed after mount', script)
        self.assertLess(script.index('restore_ready\npolicy='),
                        script.index('IFS= read -r answer </dev/tty'))
        self.assertLess(script.index('IFS= read -r answer </dev/tty'),
                        script.index('/usr/bin/kmutil configure-boot'))
        self.assertIn('restore_ready\npolicy=$(/usr/bin/bputil', script)
        for forbidden in ('bputil -n', 'bputil -s', 'bless --', 'nvram ',
                          'csrutil ', 'shutdown -', 'snapshot create',
                          'diskutil mountDisk', 'prepare-restore'):
            self.assertNotIn(forbidden, script)
        self.assertIsNone(re.search(r'(?m)^[ \t]*(?:/[^ \t]*/)?'
                                        r'(?:reboot|shutdown|nvram|csrutil|bless)\b',
                                        script))

    def test_mount_device_identifier_is_exactly_validated(self):
        script = self.expected.decode('ascii')
        validator = re.search(r'(?m)^valid_device\(\) \{.*\}$', script)
        self.assertIsNotNone(validator)
        for candidate, accepted in (('disk4s8', True), ('disk123s45', True),
                                    ('disk4', False), ('/dev/disk4s8', False),
                                    ('disk4s8extra', False), ('disk4s8;id', False),
                                    ('', False)):
            with self.subTest(candidate=candidate):
                result = subprocess.run(
                    ['/bin/sh', '-c', validator.group() + '\nvalid_device "$1"',
                     'sh', candidate], capture_output=True, text=True)
                self.assertEqual(result.returncode == 0, accepted)

    def test_displayed_command_uses_the_exact_quoted_data_path(self):
        with mock.patch.object(diag, 'source_inventory',
                               return_value=({}, self.files, self.receipt)), \
             mock.patch.object(diag, 'target_check'), \
             mock.patch.object(diag, 'payload_state', return_value='absent'), \
             mock.patch.object(diag, 'command_state', return_value='absent'):
            plan = diag.inspect()[0]
        self.assertEqual(plan['command'], "sh '/Volumes/RDXNU-Test - Data/diag2'")

    def test_bad_file_pins_fail_closed(self):
        for name, value in (
                ('console-root-diagnostic.kc', '0' * 64),
                ('sha256', '1' * 64),
                ('console-root-verification.json', 'not-a-sha')):
            files = {key: dict(item) for key, item in self.files.items()}
            files[name]['sha256'] = value
            with self.subTest(name=name), self.assertRaises(ValueError):
                diag.command_bytes(files, hashlib.sha256(self.receipt).hexdigest())
        files = {key: dict(item) for key, item in self.files.items()}
        files['extra'] = {'size': 1, 'sha256': '0' * 64, 'mode': '0o644'}
        with self.assertRaises(ValueError):
            diag.command_bytes(files, hashlib.sha256(self.receipt).hexdigest())

    def run_policy_tail(self, before, after, *, answer='DIAG',
                        system_uuid=diag.volume.TEST_SYSTEM):
        """Run the rendered confirmation and policy transition with fake tools."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            current = root / 'policy'
            next_policy = root / 'after'
            calls = root / 'calls'
            answer_file = root / 'answer'
            current.write_text(before)
            next_policy.write_text(after)
            answer_file.write_text(answer + '\n')
            bputil = root / 'bputil'
            bputil.write_text(
                '#!/bin/sh\n'
                '[ "$1" = -d ] && [ "$2" = -v ] && '
                '[ "$3" = "' + diag.volume.TEST_GROUP + '" ] || exit 5\n'
                '/bin/cat "$POLICY_FILE"\n')
            bputil.chmod(0o755)
            kmutil = root / 'kmutil'
            kmutil.write_text(
                '#!/bin/sh\n'
                '[ "$1" = configure-boot ] && [ "$2" = --compress ] && '
                '[ "$3" = --volume ] && [ "$4" = /Volumes/RDXNU-Test ] && '
                '[ "$5" = --custom-boot-object ] || exit 6\n'
                'printf "configure\\n" >> "$CALLS"\n'
                '/bin/cp "$NEXT_POLICY" "$POLICY_FILE"\n')
            kmutil.chmod(0o755)
            diskutil = root / 'diskutil'
            diskutil.write_text('#!/bin/sh\nexit 0\n')
            diskutil.chmod(0o755)
            script = self.expected.decode('ascii')
            tail = script[script.index('policy_ok() {'):]
            tail = tail.replace('/usr/bin/bputil', str(bputil))
            tail = tail.replace('/usr/bin/kmutil', str(kmutil))
            tail = tail.replace('/usr/sbin/diskutil', str(diskutil))
            tail = tail.replace('IFS= read -r answer </dev/tty',
                                'IFS= read -r answer < "$ANSWER_FILE"')
            preamble = (
                'set -eu\n'
                'fail() { printf "RDXNU_DIAG_FAIL %s\\n" "$*" >&2; exit 2; }\n'
                'verify_pins() { :; }\n'
                'restore_ready() { :; }\n'
                'cache_access_ok() { :; }\n'
                'field() { case "$2" in '
                'VolumeUUID) printf "%s" "$SYSTEM_UUID";; '
                'APFSVolumeGroupID) printf "%s" "$TEST_GROUP";; '
                'APFSContainerReference) printf "%s" "$container";; '
                'MountPoint) printf "%s" "$system_mount";; '
                'esac; }\n'
                'system_mount=/Volumes/RDXNU-Test\n'
                'container=disk3\n'
                'payload=/tmp/diagnostic-test\n')
            env = os.environ.copy()
            env.update(POLICY_FILE=str(current), NEXT_POLICY=str(next_policy),
                       CALLS=str(calls), ANSWER_FILE=str(answer_file),
                       SYSTEM_UUID=system_uuid, TEST_GROUP=diag.volume.TEST_GROUP)
            result = subprocess.run(['/bin/sh'], input=preamble + tail,
                                    text=True, capture_output=True, env=env)
            return result, calls.read_text().splitlines() if calls.exists() else []

    def test_only_confirmed_old_coih_can_transition_to_distinct_valid_coih(self):
        new_hash = 'A' * 96
        good, calls = self.run_policy_tail(policy(), policy(new_hash))
        self.assertEqual(good.returncode, 0, good.stderr)
        self.assertEqual(calls, ['configure'])
        self.assertIn('RDXNU_DIAG configured=1', good.stdout)
        for before, after, answer in (
                (policy(), policy(new_hash), 'NO'),
                (policy('B' * 96), policy(new_hash), 'DIAG'),
                (policy(paired=False), policy(new_hash), 'DIAG'),
                (policy(permissive=False), policy(new_hash), 'DIAG')):
            with self.subTest(before=before, answer=answer):
                result, calls = self.run_policy_tail(before, after, answer=answer)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(calls, [])
        bad_system, calls = self.run_policy_tail(
            policy(), policy(new_hash), system_uuid='0' * 36)
        self.assertNotEqual(bad_system.returncode, 0)
        self.assertEqual(calls, [])
        for after in (policy(), policy(diag.ARCH_COIH.lower()),
                      policy('bad'), policy(new_hash, paired=False)):
            with self.subTest(after=after):
                result, calls = self.run_policy_tail(policy(), after)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(calls, ['configure'])

    def test_publication_is_idempotent_and_refuses_conflicts(self):
        verified = {'payload_state': 'verified', 'command_state': 'verified',
                    'data_root_secure': True}
        with mock.patch.object(diag.os, 'geteuid', return_value=0), \
             mock.patch.object(diag, '_secure_data_root', return_value=False), \
             mock.patch.object(diag, 'inspect', return_value=(verified, {}, {}, b'', b'')), \
             mock.patch.object(diag, '_publish_payload') as payload, \
             mock.patch.object(diag, '_publish_command') as command:
            self.assertEqual(diag.publish()['publication_state'], 'verified')
            payload.assert_not_called()
            command.assert_not_called()
        for payload_state, command_state in (('conflict', 'absent'),
                                             ('absent', 'conflict'),
                                             ('absent', 'verified')):
            state = {'payload_state': payload_state,
                     'command_state': command_state}
            with self.subTest(state=state), \
                 mock.patch.object(diag.os, 'geteuid', return_value=0), \
                 mock.patch.object(diag, 'inspect', return_value=(state, {}, {}, b'', b'')), \
                 self.assertRaises(ValueError):
                diag.publish()
        with mock.patch.object(diag.os, 'geteuid', return_value=501), \
             mock.patch.object(diag, 'inspect') as inspect:
            with self.assertRaises(PermissionError):
                diag.publish()
            inspect.assert_not_called()

    def test_data_root_must_be_secured_before_publication(self):
        state = {'payload_state': 'absent', 'command_state': 'absent',
                 'data_root_secure': False}
        with mock.patch.object(diag.os, 'geteuid', return_value=0), \
             mock.patch.object(diag, 'inspect', return_value=(state, {}, {}, b'', b'')), \
             mock.patch.object(diag, '_secure_data_root', return_value=False), \
             mock.patch.object(diag, '_publish_payload') as payload, \
             mock.patch.object(diag, '_publish_command') as command:
            with self.assertRaises(ValueError):
                diag.publish()
            payload.assert_not_called()
            command.assert_not_called()

    def test_data_root_repair_accepts_only_the_recorded_owner_and_mode(self):
        with mock.patch.object(diag, '_open_data_root', return_value=101), \
             mock.patch.object(diag, '_assert_data_root_fd',
                               return_value=(501, 20, 0o777)), \
             mock.patch.object(diag.os, 'fchmod') as chmod, \
             mock.patch.object(diag.os, 'fchown') as chown, \
             mock.patch.object(diag.os, 'close'):
            with self.assertRaises(ValueError):
                diag._secure_data_root()
            chmod.assert_not_called()
            chown.assert_not_called()
        with mock.patch.object(diag, '_open_data_root', return_value=101), \
             mock.patch.object(diag, '_assert_data_root_fd',
                               side_effect=[diag.RECORDED_DATA_ROOT,
                                            diag.TRUSTED_DATA_ROOT]), \
             mock.patch.object(diag.os, 'fchmod') as chmod, \
             mock.patch.object(diag.os, 'fchown') as chown, \
             mock.patch.object(diag.os, 'fsync'), \
             mock.patch.object(diag.os, 'close'):
            self.assertTrue(diag._secure_data_root())
            self.assertEqual(chmod.call_args_list,
                             [mock.call(101, 0o700), mock.call(101, 0o755)])
            chown.assert_called_once_with(101, 0, 0)

    def test_failed_directory_publish_cleans_only_its_temporary_payload(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            sources = {}
            files = {}
            for name in diag.FILES.keys() - {'payload-receipt.json'}:
                path = root / ('source-' + name)
                path.write_bytes(name.encode())
                sources[name] = path
                files[name] = {'size': path.stat().st_size,
                               'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}
            receipt = b'{}\n'
            with mock.patch.object(diag, 'DATA', root), \
                 mock.patch.object(diag.os, 'fchown'), \
                 mock.patch.object(diag, '_open_data_root',
                                   side_effect=lambda: os.open(root, os.O_RDONLY | os.O_DIRECTORY)), \
                 mock.patch.object(diag, '_assert_data_root_fd',
                                   return_value=diag.TRUSTED_DATA_ROOT), \
                 mock.patch.object(diag, '_exclusive_rename',
                                   side_effect=FileExistsError('conflict')), \
                 self.assertRaises(FileExistsError):
                diag._publish_payload(sources, files, receipt)
            self.assertEqual({path.name for path in root.iterdir()},
                             {path.name for path in sources.values()})

    def test_successful_temporary_publication_is_verified_and_idempotent(self):
        """Exercise real copy, digest, exclusive link, and inode preservation."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source_dir = root / 'sources'
            source_dir.mkdir()
            sources = {}
            files = {}
            for name in sorted(diag.FILES.keys() - {'payload-receipt.json'}):
                path = source_dir / name
                path.write_bytes((name + '\n').encode() * 3)
                sources[name] = path
                files[name] = {
                    'size': path.stat().st_size,
                    'sha256': hashlib.sha256(path.read_bytes()).hexdigest(),
                }
            receipt = b'{"state":"test-diagnostic"}\n'
            real_lstat = Path.lstat

            def root_owned_lstat(path, *args, **kwargs):
                info = real_lstat(path, *args, **kwargs)
                if Path(path).is_relative_to(root):
                    return SimpleNamespace(st_mode=info.st_mode, st_uid=0,
                                           st_size=info.st_size)
                return info

            def exclusive_rename(parent_fd, source, target):
                try:
                    os.stat(target, dir_fd=parent_fd, follow_symlinks=False)
                except FileNotFoundError:
                    os.rename(source, target, src_dir_fd=parent_fd,
                              dst_dir_fd=parent_fd)
                else:
                    raise FileExistsError(target)

            with mock.patch.object(diag, 'DATA', root), \
                 mock.patch.object(diag.os, 'fchown'), \
                 mock.patch.object(diag, '_open_data_root',
                                   side_effect=lambda: os.open(root, os.O_RDONLY | os.O_DIRECTORY)), \
                 mock.patch.object(diag, '_assert_data_root_fd',
                                   return_value=diag.TRUSTED_DATA_ROOT), \
                 mock.patch.object(diag, '_exclusive_rename',
                                   side_effect=exclusive_rename), \
                 mock.patch.object(Path, 'lstat', root_owned_lstat):
                payload_inode = diag._publish_payload(sources, files, receipt)
                command_inode = diag._publish_command(self.expected)
                payload = root / diag.PAYLOAD
                command = root / diag.COMMAND
                self.assertEqual(diag.payload_state(root, files, receipt), 'verified')
                self.assertEqual(diag.command_state(root, self.expected), 'verified')
                self.assertEqual((payload.stat().st_dev, payload.stat().st_ino),
                                 payload_inode)
                self.assertEqual((command.stat().st_dev, command.stat().st_ino),
                                 command_inode)
                self.assertEqual(command.read_bytes(), self.expected)
                for name, source in sources.items():
                    self.assertEqual((payload / name).read_bytes(), source.read_bytes())
                self.assertEqual((payload / 'payload-receipt.json').read_bytes(), receipt)
                self.assertEqual({path.name for path in payload.iterdir()},
                                 set(diag.FILES))

                def local_inspect():
                    state = {
                        'payload_state': diag.payload_state(root, files, receipt),
                        'command_state': diag.command_state(root, self.expected),
                        'data_root_secure': True,
                    }
                    return state, sources, files, receipt, self.expected

                with mock.patch.object(diag.os, 'geteuid', return_value=0), \
                     mock.patch.object(diag, '_secure_data_root', return_value=False), \
                     mock.patch.object(diag, 'inspect', side_effect=local_inspect):
                    repeat = diag.publish()
                self.assertEqual(repeat['publication_state'], 'verified')
                self.assertEqual((payload.stat().st_dev, payload.stat().st_ino),
                                 payload_inode)
                self.assertEqual((command.stat().st_dev, command.stat().st_ino),
                                 command_inode)
                self.assertFalse(any(path.name.startswith(diag.TEMP_PREFIX) or
                                     path.name.startswith(diag.COMMAND_TEMP_PREFIX)
                                     for path in root.iterdir()))

                command.unlink()
                command.write_bytes(b'conflicting diag command\n')
                conflict_inode = command.stat().st_ino
                with self.assertRaises(FileExistsError):
                    diag._publish_command(self.expected)
                self.assertEqual(command.stat().st_ino, conflict_inode)
                self.assertEqual(command.read_bytes(), b'conflicting diag command\n')
                self.assertEqual(diag.command_state(root, self.expected), 'conflict')
                self.assertFalse(any(path.name.startswith(diag.COMMAND_TEMP_PREFIX)
                                     for path in root.iterdir()))


if __name__ == '__main__':
    unittest.main()
