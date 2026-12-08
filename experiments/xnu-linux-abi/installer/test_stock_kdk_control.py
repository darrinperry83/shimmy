#!/usr/bin/env python3
"""Offline checks for the exact stock XNU control and Recovery command."""

import hashlib
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_stock_kdk_control as stage


class StockKDKControlTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sources, cls.files, cls.receipt = stage.sources_and_receipt()

    def test_stock_source_is_pinned_and_has_expected_kernel(self):
        self.assertEqual(stage.digest(stage.STOCK_KC), stage.COLLECTION_SHA256)
        self.assertEqual(stage.digest(stage.STOCK_RECEIPT),
                         stage.STOCK_RECEIPT_SHA256)
        self.assertEqual(len(stage.M1N1_COIH), 96)
        self.assertEqual(self.sources['control.kc'], stage.STOCK_KC)

    def test_recovery_command_is_syntactically_valid_and_guarded(self):
        command = stage.command_bytes(
            self.files, hashlib.sha256(self.receipt).hexdigest())
        subprocess.run(['/bin/sh', '-n'], input=command, check=True)
        self.assertIn(b'RDXNU_STOCK configured=1', command)
        self.assertIn(b'kernel_uuid=24CFFB64-4032-38AF-AD6A-48C74B5137BD',
                      command)
        self.assertIn(b'IFS= read -r answer </dev/tty', command)
        self.assertIn(b'policy_ok "$policy" || fail', command)
        self.assertIn(b'paired_permissive "$after" || fail', command)
        self.assertIn(b'kernelcache.custom.$new_coih_upper', command)
        self.assertIn(b'active_name=$(/bin/cat "$active_file")', command)
        self.assertIn(b'WritableVolume)" = false', command)
        self.assertIn(b'--compress --volume "$system_mount" --custom-boot-object',
                      command)
        self.assertEqual(command.count(b'/usr/bin/kmutil configure-boot'), 1)
        for forbidden in (b'bputil -n', b'bputil -s', b'bless --', b'nvram ',
                          b'--raw --entry-point', b'__KC_SHA__'):
            self.assertNotIn(forbidden, command)

    def test_altered_collection_pin_is_rejected(self):
        files = {name: dict(item) for name, item in self.files.items()}
        files['control.kc']['sha256'] = '0' * 64
        with self.assertRaises(ValueError):
            stage.command_bytes(files, hashlib.sha256(self.receipt).hexdigest())

    def test_nonroot_cannot_publish(self):
        with mock.patch.object(stage.os, 'geteuid', return_value=501):
            with self.assertRaises(PermissionError):
                stage.publish()


if __name__ == '__main__':
    unittest.main()
