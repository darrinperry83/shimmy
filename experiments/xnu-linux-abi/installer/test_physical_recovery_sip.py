#!/usr/bin/env python3
"""Exercise the Recovery helper's actual sip0 parser with synthetic policy text."""

from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import unittest


HELPER = Path(__file__).with_name('physical_recovery.sh')
SOURCE = HELPER.read_text()
MATCH = re.search(r'^require_sip_unrestricted_fs\(\) \{\n.*?^\}', SOURCE,
                  re.MULTILINE | re.DOTALL)
CACHE_MATCH = re.search(r'^cache_restricted\(\) \{\n.*?^\}', SOURCE,
                        re.MULTILINE | re.DOTALL)
ACCESS_MATCH = re.search(r'^require_cache_access\(\) \{\n.*?^\}', SOURCE,
                         re.MULTILINE | re.DOTALL)
PAIRED_MATCH = re.search(r'^require_paired_policy\(\) \{\n.*?^\}', SOURCE,
                         re.MULTILINE | re.DOTALL)
sys.path.insert(0, str(HELPER.parent))
import physical_runtime_plan as runtime


class RecoverySipGateTests(unittest.TestCase):
    def check_policy(self, sip_line, expected_pass):
        self.assertIsNotNone(MATCH, 'Recovery helper has no sip0 gate')
        program = '''set -eu
fail() { printf '%s\\n' "$*" >&2; exit 1; }
''' + MATCH.group(0) + '''
policy=$(cat)
require_sip_unrestricted_fs "$policy"
'''
        output = subprocess.run(['/bin/sh', '-c', program], input=sip_line,
                                text=True, capture_output=True, check=False)
        self.assertEqual(output.returncode == 0, expected_pass, output.stderr)
        return output

    def test_absent_or_missing_sip0_fails(self):
        for policy in ('SIP Status: Enabled (sip0): absent\n',
                       'Security Mode: Permissive (smb0 && smb1): 1\n'):
            with self.subTest(policy=policy):
                self.check_policy(policy, False)

    def test_invalid_or_ambiguous_sip0_fails(self):
        for policy in ('SIP Status: Customized (sip0): 2g\n',
                       'SIP Status: Customized (sip0): 2\n'
                       'SIP Status: Customized (sip0): 7f\n',
                       'SIP Status: Customized (sip0): 00000000000000002\n'):
            with self.subTest(policy=policy):
                self.check_policy(policy, False)

    def test_sip0_without_filesystem_bit_fails(self):
        for value in ('0', '1', '4', '7d'):
            with self.subTest(value=value):
                self.check_policy(f'SIP Status: Customized (sip0): {value}\n', False)

    def test_sip0_with_filesystem_bit_passes(self):
        for value in ('2', '3', '7f', '0000000000000002', 'ffffffffffffffff'):
            with self.subTest(value=value):
                result = self.check_policy(
                    f'Security Mode: Permissive (smb0 && smb1): 1\n'
                    f'SIP Status: Customized (sip0): {value}\n', True)
                self.assertIn('CSR_ALLOW_UNRESTRICTED_FS', result.stdout)

    def test_gate_precedes_configure_boot(self):
        configure = SOURCE.index('/usr/bin/kmutil configure-boot')
        gate = SOURCE.index('require_cache_access "$policy" "$target"')
        self.assertLess(gate, configure)
        self.assertGreater(gate, SOURCE.index('[ "$action" = configure ] || exit 0'))
        after = SOURCE.index('require_cache_access "$policy" "$target"', configure)
        self.assertGreater(after, SOURCE.index('require_paired_policy "$policy"', configure))
        self.assertLess(after, SOURCE.index("fail 'kmutil completed", configure))

    def test_paired_policy_requires_explicit_one_true_recovery_and_status(self):
        self.assertIsNotNone(PAIRED_MATCH)
        program = '''set -eu
fail() { printf '%s\\n' "$*" >&2; exit 1; }
''' + PAIRED_MATCH.group(0) + '''
policy=$(cat)
require_paired_policy "$policy"
'''
        for policy, expected in (
            ('one true recoveryOS\nOS Pairing Status : Paired\n', True),
            ('one true recoveryOS\nOS Pairing Status : Unpaired\n', False),
            ('one true recoveryOS\nOther: Paired\n', False),
            ('OS Pairing Status : Paired\n', False),
        ):
            with self.subTest(policy=policy):
                setup = 'policy=' + shlex.quote(policy) + '\n'
                result = subprocess.run(['/bin/sh'], input=program.replace(
                    'policy=$(cat)', setup.rstrip()), text=True, capture_output=True)
                self.assertEqual(result.returncode == 0, expected, result.stderr)

    def test_restricted_cache_or_sip_bit_is_required(self):
        self.assertIsNotNone(CACHE_MATCH)
        self.assertIsNotNone(ACCESS_MATCH)
        names = [item[0] for item in runtime.PINNED[2:]]
        self.assertEqual(len(names), 13)
        self.assertEqual(set(names), set(re.findall(r'\bdyld_shared_cache_arm64e(?:\.[\w.]+)?',
                                                    CACHE_MATCH.group(0))))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / 'System/Library/dyld'
            cache.mkdir(parents=True)
            for name in names:
                (cache / name).write_bytes(b'cache')
            program = '''set -eu
fail() { printf '%s\\n' "$*" >&2; exit 1; }
stat() {
    case "$2" in
        %u) if [ "$bad_owner" = "$3" ]; then printf 501; else printf 0; fi ;;
        %g) printf 0 ;;
        %d) printf 7 ;;
        %f) if [ "$missing_flag" = "$3" ]; then printf 0; else printf 524288; fi ;;
        *) return 1 ;;
    esac
}
''' + MATCH.group(0) + '\n' + CACHE_MATCH.group(0).replace('/usr/bin/stat', 'stat') + '\n' + ACCESS_MATCH.group(0) + '''
require_cache_access "$policy" "$root"
'''

            def check(policy, missing_flag='', bad_owner='', expected=True):
                setup = ('root=' + shlex.quote(str(root)) + '\n' +
                         'policy=' + shlex.quote(policy) + '\n' +
                         'missing_flag=' + shlex.quote(missing_flag) + '\n' +
                         'bad_owner=' + shlex.quote(bad_owner) + '\n')
                result = subprocess.run(['/bin/sh'], input=program.replace(
                    'require_cache_access "$policy" "$root"',
                    setup + 'require_cache_access "$policy" "$root"'),
                    text=True, capture_output=True)
                self.assertEqual(result.returncode == 0, expected, result.stderr)
                return result

            self.assertIn('SF_RESTRICTED', check('SIP Status: Enabled (sip0): absent').stdout)
            missing = str(cache / names[0])
            check('SIP Status: Enabled (sip0): absent', missing_flag=missing, expected=False)
            self.assertIn('CSR_ALLOW_UNRESTRICTED_FS', check(
                'SIP Status: Customized (sip0): 2', missing_flag=missing).stdout)
            check('SIP Status: Enabled (sip0): absent', bad_owner=missing, expected=False)
            (cache / names[0]).unlink()
            (cache / names[0]).symlink_to(cache / names[1])
            check('SIP Status: Enabled (sip0): absent', expected=False)


if __name__ == '__main__':
    unittest.main()
