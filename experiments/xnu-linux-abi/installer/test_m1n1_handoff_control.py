#!/usr/bin/env python3
"""Offline safety checks for the raw handoff control and Recovery command."""

import hashlib
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_m1n1_handoff_control as stage


class HandoffControlTests(unittest.TestCase):
    def test_source_is_verified_raw_control_without_payload(self):
        proof = stage.control.verify()
        self.assertEqual(proof['raw_entry_point'], 2048)
        self.assertFalse(proof['release'])
        self.assertFalse(proof['chainloading'])
        self.assertFalse(proof['appended_payload'])

    def test_generated_recovery_command_is_syntactically_valid_and_guarded(self):
        _sources, files, receipt = stage.sources_and_receipt()
        command = stage.command_bytes(files, hashlib.sha256(receipt).hexdigest())
        subprocess.run(['/bin/sh', '-n'], input=command, check=True)
        self.assertIn(b'--raw --entry-point 2048 --lowest-virtual-address 0', command)
        self.assertIn(b'IFS= read -r answer </dev/tty', command)
        self.assertIn(b'policy_ok "$policy" || fail', command)
        self.assertIn(b'paired_permissive "$after" || fail', command)
        self.assertIn(b'kernelcache.custom.$new_coih_upper', command)
        self.assertIn(b'active_name=$(/bin/cat "$active_file")', command)
        self.assertIn(b'New Preboot object missing', command)
        self.assertNotIn(b'__COMMAND_SHA__', command)

    def test_changed_binary_pin_is_rejected_before_render(self):
        _sources, files, receipt = stage.sources_and_receipt()
        files['m1n1.bin']['sha256'] = '0' * 64
        with self.assertRaises(ValueError):
            stage.command_bytes(files, hashlib.sha256(receipt).hexdigest())

    def test_nonroot_cannot_stage(self):
        with mock.patch.object(stage.os, 'geteuid', return_value=501):
            with self.assertRaises(PermissionError):
                stage.publish()


if __name__ == '__main__':
    unittest.main()
