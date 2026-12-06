"""Focused checks for the offline T6020 branch builder and risk gate."""
from pathlib import Path
import hashlib
import tempfile
import unittest

from make_nonhalting_entry import branch_word, build
from prepare_console_marker import (ANCHOR, BOOT_ARG, INCLUDE_ANCHOR,
                                    INSERT, MARKER, PRINT_HEADER, TARGET, stage)
from verify_nonhalting_entry import branch_target


class NonhaltingEntryTests(unittest.TestCase):
    def test_forward_and_backward_branch_round_trip(self):
        source = 0xfffffe000c1d0004
        for target in (source + 0x53a4, source - 0x53a4):
            self.assertEqual(branch_target(source, branch_word(source, target)), target)

    def test_branch_rejects_unaligned_and_out_of_range_target(self):
        with self.assertRaisesRegex(ValueError, 'unaligned'):
            branch_word(0x1000, 0x1001)
        with self.assertRaisesRegex(ValueError, 'out of range'):
            branch_word(0x1000, 0x80001000)

    def test_early_framebuffer_mapping_requires_explicit_acknowledgement(self):
        with self.assertRaisesRegex(ValueError, 'early framebuffer mapping is unverified'):
            build(Path('/nonexistent/bundle'), Path('/nonexistent/output'))

    def test_console_marker_stages_after_mapping_without_touching_xnu(self):
        root = Path(__file__).resolve().parent.parent / 'out/xnu'
        source = root / TARGET
        before = source.read_bytes()
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / 'arm_init_sptm.c'
            report = stage(root, output)
            expected = (before.decode()
                        .replace(INCLUDE_ANCHOR, INCLUDE_ANCHOR + PRINT_HEADER, 1)
                        .replace(ANCHOR, ANCHOR + INSERT, 1))
            self.assertEqual(output.read_text(), expected)
            self.assertEqual((root / TARGET).read_bytes(), before)
            self.assertEqual(report['source_sha256'], hashlib.sha256(before).hexdigest())
            self.assertIn(BOOT_ARG, output.read_text())
            self.assertIn(MARKER, output.read_text())
            self.assertFalse(report['direct_framebuffer_access'])
            self.assertFalse(report['compile_proof'])
            self.assertFalse(report['physical_boot_observed'])


if __name__ == '__main__':
    unittest.main()
