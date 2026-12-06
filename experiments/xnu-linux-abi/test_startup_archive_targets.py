#!/usr/bin/env python3
"""Target-specific checks for the pinned KDK Linux entry bridge."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import startup_archive as bridge
import startup_prepare


class EntryBridgeTargetTests(unittest.TestCase):
    def test_pinned_kdk_archives_have_redirectable_locore(self):
        kdk = Path('/Library/Developer/KDKs/KDK_26.5.1_25F80.kdk')
        if not kdk.is_dir():
            self.skipTest('matching installed KDK is unavailable')
        for machine, (archive_sha, locore_sha) in bridge.SUPPORT.items():
            with self.subTest(machine=machine):
                source = kdk / f'System/Library/KernelSupport/lib{machine}.os.DEVELOPMENT.a'
                self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), archive_sha)
                locore = subprocess.check_output(['xcrun', 'ar', '-p', str(source), 'locore.o'])
                self.assertEqual(hashlib.sha256(locore).hexdigest(), locore_sha)
                self.assertNotEqual(bridge.redirect(locore, locore_sha), locore)

    def test_real_t6030_linked_calls_when_artifact_is_available(self):
        out = Path(__file__).resolve().parent / 'out/t6030'
        reports = list(out.glob('baseline-*-physical-boot/build-result.json'))
        if len(reports) != 1:
            self.skipTest('T6030 full personality artifact is unavailable')
        report = json.loads(reports[0].read_text())
        self.assertEqual(report['state'], 'built')
        kernel = Path(report['kernel'] + '.unstripped')
        self.assertEqual(bridge.verify_linked(kernel, 'T6030'),
                         report['startup_linked_entry'])

    def test_new_machine_linked_calls_require_count_order_and_position(self):
        base = 0x100000000
        calls = [(0x1850, '_rd_linux_entry_sign'),
                 (0x1d98, '_rd_linux_entry_sign'),
                 (0x1e40, '_rd_linux_entry_check'),
                 (0x229c, '_rd_linux_entry_check')]

        def disassembly(items):
            return '\n'.join(f'{base + offset:x}:\t\tbl\t0x2000 <{name}>'
                             for offset, name in items)

        def output(args, **_kwargs):
            if args[1] == 'nm':
                return f'{base:x} T _ExceptionVectorsBase\n'
            if '--disassemble-symbols=_rd_linux_entry_sign,_rd_linux_entry_check' in args:
                return 'bl 0x2000 <_ml_sign_thread_state>\nbl 0x3000 <_ml_check_signed_state>\n'
            return disassembly(calls)

        with mock.patch.object(bridge.subprocess, 'check_output', side_effect=output):
            result = bridge.verify_linked('/tmp/custom-kernel', 'T6030')
            self.assertEqual(list(result['entry_calls'].values()), [name for _, name in calls])

            def missing(args, **kwargs):
                if '--start-address=' + hex(base) in args:
                    return disassembly(calls[:-1])
                return output(args, **kwargs)

            with mock.patch.object(bridge.subprocess, 'check_output', side_effect=missing):
                with self.assertRaisesRegex(ValueError, 'call pattern changed'):
                    bridge.verify_linked('/tmp/custom-kernel', 'T6030')

            def bypass(args, **kwargs):
                if '--start-address=' + hex(base) in args:
                    return disassembly(calls + [(0x2500, '_ml_sign_thread_state')])
                return output(args, **kwargs)

            with mock.patch.object(bridge.subprocess, 'check_output', side_effect=bypass):
                with self.assertRaisesRegex(ValueError, 'call pattern changed'):
                    bridge.verify_linked('/tmp/custom-kernel', 'T6030')

            def extra(args, **kwargs):
                if '--start-address=' + hex(base) in args:
                    return disassembly(calls + [(0x2500, '_rd_linux_entry_sign')])
                return output(args, **kwargs)

            with mock.patch.object(bridge.subprocess, 'check_output', side_effect=extra):
                with self.assertRaisesRegex(ValueError, 'call pattern changed'):
                    bridge.verify_linked('/tmp/custom-kernel', 'T6030')

            def moved(args, **kwargs):
                if '--start-address=' + hex(base) in args:
                    return disassembly([(calls[0][0] - 0x800, calls[0][1]), *calls[1:]])
                return output(args, **kwargs)

            with mock.patch.object(bridge.subprocess, 'check_output', side_effect=moved):
                with self.assertRaisesRegex(ValueError, 'call pattern changed'):
                    bridge.verify_linked('/tmp/custom-kernel', 'T6030')

    def test_new_machine_offsets_compare_to_its_raw_kernel_baseline(self):
        with tempfile.TemporaryDirectory() as temp:
            here = Path(temp)
            relative = 'obj/DEVELOPMENT_ARM64_T6030/osfmk/DEVELOPMENT/assym.s'
            baseline = here / 'out/xnu/BUILD' / relative
            candidate_root = here / 'candidate'
            candidate = candidate_root / relative
            baseline.parent.mkdir(parents=True)
            candidate.parent.mkdir(parents=True)
            baseline.write_text('#define TH_ARM_MACHINE_FLAGS 100\n#define ACT_THREAD_SIZE 200\n')
            candidate.write_text('#define TH_ARM_MACHINE_FLAGS 100\n#define ACT_THREAD_SIZE 200\n'
                                 '#define ACT_RDXNU_THREAD_SIZE 208\n')
            with mock.patch.object(startup_prepare, 'HERE', here):
                self.assertTrue(startup_prepare.verify_offsets(candidate_root, 'T6030')
                                ['existing_definitions_unchanged'])
                candidate.write_text(candidate.read_text().replace('ACT_THREAD_SIZE 200',
                                                                   'ACT_THREAD_SIZE 201'))
                with self.assertRaisesRegex(ValueError, 'native assembly definitions changed'):
                    startup_prepare.verify_offsets(candidate_root, 'T6030')


if __name__ == '__main__':
    unittest.main()
