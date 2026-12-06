#!/usr/bin/env python3
"""Offline checks for the generated, read-only Recovery shortcut."""

import hashlib
from pathlib import Path
import shlex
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
    def test_script_is_syntax_valid_and_only_inspects_boot_policy(self):
        script = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL).decode('ascii')
        self.assertIn("payload=$data/" + PAYLOAD, script)
        self.assertIn('RDXNU_CHECK pairing=', script)
        self.assertIn('sip_fs_bit_0x2=', script)
        self.assertIn('cache_restricted=', script)
        self.assertIn('access_gate=', script)
        self.assertIn('physical_recovery.sh\" inspect', script)
        self.assertIn('/usr/bin/bputil -d -v', script)
        self.assertIn('arch_candidate_installed_by_go=no', script)
        self.assertIn('Do not boot RDXNU-Test until the verified configure step succeeds',
                      script)
        self.assertIn('RDXNU_CHECK report_saved=', script)
        self.assertNotIn('/usr/bin/bputil -n', script)
        self.assertNotIn('physical_recovery.sh\" configure', script)
        self.assertNotIn('prepare-restore', script)
        self.assertNotIn('kmutil ', script)
        self.assertNotIn('diskutil mount', script)
        completed = subprocess.run(['/bin/sh', '-n'], input=script,
                                   text=True, capture_output=True)
        self.assertEqual(completed.returncode, 0, completed.stderr)

    def test_previous_shortcut_version_is_byte_identical_to_staged_one(self):
        previous = stage.shortcut_bytes(
            PAYLOAD, '7513fe258e70734f81768da68c7089698d2c3a277040e7f1494937ec6b22d2cf',
            '04cb3f89a997c41cd15a6be50101701988f0fd8865c566929fba228587f71027',
            '3c5f16750cd469a8b2356a6a8f2781f6a2f1dfca491dd58c41137472a0c8c06f',
            version=1)
        self.assertEqual(hashlib.sha256(previous).hexdigest(),
                         '833ace5257050939726e41931b491c96fcbcdd44a49ec8f5698809e977cb13fb')

    def test_v2_renderer_is_byte_identical_for_recovery_migration(self):
        prior = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL, version=2)
        self.assertEqual(hashlib.sha256(prior).hexdigest(),
                         'a8df42b7ae95a63e73cb8272669a9ada03a97ee6c74625d44fd19d35e3869cb0')

    def test_revised_shortcut_requires_full_matching_helper_hash(self):
        revised = stage.payload_name('1316C8CD-A918-3136-BBD7-585213331127', HELPER)
        script = stage.shortcut_bytes(revised, RECEIPT, HELPER, TOOL).decode('ascii')
        self.assertIn('payload=$data/' + revised, script)
        self.assertIn('arch_candidate_installed_by_go=no', script)
        self.assertEqual(subprocess.run(['/bin/sh', '-n'], input=script, text=True,
                                        capture_output=True).returncode, 0)
        with self.assertRaisesRegex(ValueError, 'unsafe Recovery shortcut payload name'):
            stage.shortcut_bytes(revised[:-1] + '0', RECEIPT, HELPER, TOOL)
        with self.assertRaisesRegex(ValueError, 'unsafe Recovery shortcut payload name'):
            stage.shortcut_bytes(revised, RECEIPT, HELPER, TOOL, version=1)

    def test_report_is_exclusive_macos_readable_and_does_not_overwrite_symlink(self):
        script = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL).decode('ascii')
        start = script.index('stamp=$(')
        end = script.index('[ "$paired" = yes ] &&', start)
        block = script[start:end]
        with tempfile.TemporaryDirectory() as directory:
            setup = ('set -eu\n'
                     f'data={directory!r}\n'
                     'paired=yes\nsip_fs=no\ninspector=pass\n'
                     'cache_restricted=yes\naccess_gate=yes\n')
            completed = subprocess.run(['/bin/sh'], input=setup + block,
                                       text=True, capture_output=True)
            self.assertEqual(completed.returncode, 0, completed.stderr)
            reports = list(Path(directory).glob('.rdxnu-recovery-check.*'))
            self.assertEqual(len(reports), 1)
            self.assertEqual(reports[0].stat().st_mode & 0o777, 0o644)
            self.assertIn('pairing=yes\nsip_fs_bit_0x2=no\nstaged_inspect=pass\n'
                          'cache_restricted=yes\naccess_gate=yes\n',
                          reports[0].read_text())
            self.assertIn('RDXNU_CHECK report_saved=', completed.stdout)

            outside = Path(directory) / 'outside'
            outside.write_text('keep')
            conflict = Path(directory) / 'report-conflict'
            conflict.symlink_to(outside)
            collision = block.replace('report="$data/.rdxnu-recovery-check.$stamp.$$"',
                                      'report="$data/report-conflict"')
            attempted = subprocess.run(['/bin/sh'], input=setup + collision,
                                       text=True, capture_output=True)
            self.assertEqual(attempted.returncode, 0, attempted.stderr)
            self.assertIn('report_save_failed=1', attempted.stdout)
            self.assertEqual(outside.read_text(), 'keep')

    def test_v3_cache_access_gate_reports_and_requires_pairing_and_inspection(self):
        script = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL).decode('ascii')
        block = script[script.index('cache_restricted=no'):]
        block = block.replace(
            'system_mount=$(field "$system" MountPoint 2>/dev/null || :)',
            'system_mount="$test_mount"', 1)
        block = block.replace('case "$root" in /Volumes/*)', 'case "$root" in /*)', 1)
        block = block.replace('/usr/bin/stat', 'fake_stat')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / 'System/Library/dyld'
            cache.mkdir(parents=True)
            for name in stage.cache_names():
                (cache / name).write_bytes(b'cache')
            first = str(cache / stage.cache_names()[0])
            stat_function = '''fake_stat() {
    case "$2" in
        %u|%g) printf 0 ;;
        %d) printf 7 ;;
        %f) if [ "$missing_flag" = "$3" ]; then printf 0; else printf 524288; fi ;;
        *) return 1 ;;
    esac
}
'''

            def run(*, missing='', sip='no', paired='yes', inspector='pass'):
                setup = ('set -eu\n' +
                         'data=' + shlex.quote(str(root)) + '\n' +
                         'test_mount=' + shlex.quote(str(root)) + '\n' +
                         'missing_flag=' + shlex.quote(missing) + '\n' +
                         'sip_fs=' + sip + '\n' +
                         'paired=' + paired + '\n' +
                         'inspector=' + inspector + '\n' + stat_function)
                result = subprocess.run(['/bin/sh'], input=setup + block,
                                        text=True, capture_output=True)
                marker = 'RDXNU_CHECK report_saved='
                self.assertIn(marker, result.stdout, result.stderr)
                report = Path(result.stdout.split(marker, 1)[1].splitlines()[0])
                return result, report.read_text()

            result, report = run()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('cache_restricted=yes\naccess_gate=yes\n', report)
            self.assertIn('RDXNU_STOP: go only inspected Recovery', result.stdout)
            result, report = run(missing=first)
            self.assertEqual(result.returncode, 3, result.stderr)
            self.assertIn('cache_restricted=no\naccess_gate=no\n', report)
            result, report = run(missing=first, sip='yes')
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('cache_restricted=no\naccess_gate=yes\n', report)
            self.assertEqual(run(paired='no')[0].returncode, 3)
            self.assertEqual(run(inspector='fail')[0].returncode, 3)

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

    def test_explicit_refresh_replaces_only_verified_previous_shortcut(self):
        with tempfile.TemporaryDirectory() as directory:
            data = Path(directory)
            previous = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL,
                                            version=1)
            updated = stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL)
            stage.publish_shortcut(data, previous)
            self.assertEqual(stage.replace_verified_shortcut(data, previous, updated),
                             'refreshed')
            self.assertEqual(stage.replace_verified_shortcut(data, previous, updated),
                             'verified')
            self.assertEqual((data / 'go').read_bytes(), updated)
            (data / 'go').write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'verified previous version'):
                stage.replace_verified_shortcut(data, previous, updated)
            self.assertEqual((data / 'go').read_bytes(), b'changed')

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
                (data / 'go').write_bytes(stage.shortcut_bytes(
                    PAYLOAD, RECEIPT, HELPER, TOOL, version=1))
                with self.assertRaisesRegex(ValueError, 'explicit --refresh-check'):
                    stage.stage_shortcut(volumes / 'candidate')
                refreshed = stage.stage_shortcut(volumes / 'candidate', refresh=True)
            self.assertEqual(first['typed_command'], 'sh /Volumes/RDXNU*Data/go')
            self.assertEqual(first['state'], 'verified')
            self.assertEqual(second, first)
            self.assertEqual(refreshed, first)
            self.assertEqual((data / 'go').read_bytes(),
                             stage.shortcut_bytes(PAYLOAD, RECEIPT, HELPER, TOOL))


if __name__ == '__main__':
    unittest.main()
