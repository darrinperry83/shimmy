#!/usr/bin/env python3
"""Focused fail-closed checks for the read-only physical runtime plan."""

import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import physical_runtime_plan as plan


def sha(data):
    return hashlib.sha256(data).hexdigest()


class RuntimePlanTests(unittest.TestCase):
    def test_pinned_file_rejects_changed_content_and_symlink(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp) / 'dyld'
            target.write_bytes(b'expected')
            plan.verify_pinned_file(target, 8, sha(b'expected'))
            with self.assertRaisesRegex(ValueError, '25F80 asset changed'):
                plan.verify_pinned_file(target, 8, sha(b'changed!'))
            link = Path(temp) / 'link'
            link.symlink_to(target)
            with self.assertRaisesRegex(ValueError, 'standalone regular file'):
                plan.verify_pinned_file(link, 8, sha(b'expected'))

    def test_destination_probe_never_follows_parent_symlink(self):
        with tempfile.TemporaryDirectory() as temp:
            stub = Path(temp) / 'stub'
            outside = Path(temp) / 'outside'
            stub.mkdir()
            outside.mkdir()
            (outside / 'dyld').write_bytes(b'asset')
            (stub / 'usr').symlink_to(outside, target_is_directory=True)
            with mock.patch.object(plan, 'STUB', stub):
                self.assertEqual(plan.destination_status('/usr/dyld', 5, sha(b'asset')),
                                 'unsafe-parent-symlink')

    def test_destination_reports_verified_and_conflicting_bytes(self):
        with tempfile.TemporaryDirectory() as temp:
            stub = Path(temp)
            (stub / 'sbin').mkdir()
            target = stub / 'sbin/rdxnu-init'
            target.write_bytes(b'candidate')
            with mock.patch.object(plan, 'STUB', stub):
                self.assertEqual(plan.destination_status('/sbin/rdxnu-init', 9, sha(b'candidate')),
                                 'verified')
                self.assertEqual(plan.destination_status('/sbin/rdxnu-init', 9, sha(b'different')),
                                 'content-conflict')
                self.assertEqual(plan.destination_status('/usr/lib/dyld', 10, sha(b'different')),
                                 'missing')

    def test_bootstrap_receipt_rejects_changed_binary_before_codesign(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            binary = base / 'rdxnu-init'
            source = base / 'rdxnu_init.c'
            receipt_path = base / 'receipt.json'
            binary.write_bytes(b'changed binary')
            source.write_bytes(b'source')
            receipt = {
                'schema': 1, 'artifact': 'out/physical-bootstrap/rdxnu-init',
                'destination': '/sbin/rdxnu-init', 'architecture': 'arm64',
                'dylinker': '/usr/lib/dyld', 'mount_helper': '/sbin/mount_apfs',
                'runtime_closure_verified': False, 'bootable': False,
                'direct_dylibs': sorted(plan.DIRECT_INIT),
                'observed_host_runtime_closure': plan.EXPECTED_CLOSURE,
                'sha256': sha(b'original binary'), 'source_sha256': sha(b'source'),
            }
            receipt_path.write_text(json.dumps(receipt))
            with (mock.patch.object(plan, 'BOOTSTRAP', binary),
                  mock.patch.object(plan, 'BOOTSTRAP_SOURCE', source),
                  mock.patch.object(plan, 'BOOTSTRAP_RECEIPT', receipt_path),
                  mock.patch.object(plan.subprocess, 'run') as run):
                with self.assertRaisesRegex(ValueError, 'binary/source changed'):
                    plan.verify_bootstrap()
                run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
