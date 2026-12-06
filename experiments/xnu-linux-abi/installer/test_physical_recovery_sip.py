#!/usr/bin/env python3
"""Exercise the Recovery helper's actual sip0 parser with synthetic policy text."""

from pathlib import Path
import re
import subprocess
import unittest


HELPER = Path(__file__).with_name('physical_recovery.sh')
SOURCE = HELPER.read_text()
MATCH = re.search(r'^require_sip_unrestricted_fs\(\) \{\n.*?^\}', SOURCE,
                  re.MULTILINE | re.DOTALL)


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
        gate = SOURCE.index('require_sip_unrestricted_fs "$policy"')
        self.assertLess(gate, configure)
        self.assertGreater(gate, SOURCE.index('[ "$action" = configure ] || exit 0'))


if __name__ == '__main__':
    unittest.main()
