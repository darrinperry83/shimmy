"""Exercise the reversible verbose-boot transaction without writing NVRAM."""

import os
from pathlib import Path
import stat
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

import verbose_boot_args as verbose


class VerboseBootArgsTests(unittest.TestCase):
    def test_append_preserves_old_tokens_and_exact_restorable_bytes(self):
        original = '-arm64e_preview_abi amfi_get_out_of_my_way=1'
        self.assertEqual(verbose.with_verbose(original), original + ' -v')
        self.assertEqual(verbose.with_verbose(original + '  '), original + '  -v')
        self.assertEqual(verbose.with_verbose(None), '-v')
        self.assertEqual(verbose.with_verbose(''), '-v')
        with self.assertRaisesRegex(ValueError, 'already exists'):
            verbose.with_verbose(original + ' -v')
        with self.assertRaisesRegex(ValueError, 'unsafe'):
            verbose.with_verbose('bad\nvalue')

    def test_read_only_nvram_parser_and_argv_only_writer(self):
        with mock.patch.object(verbose.subprocess, 'check_output',
                               return_value=b'foo\tbar\nboot-args\talpha beta\n') as read:
            self.assertEqual(verbose.read_boot_args(), 'alpha beta')
            read.assert_called_once_with([verbose.NVRAM, '-p'])
        with mock.patch.object(verbose.subprocess, 'check_output',
                               return_value=b'foo\tbar\n'):
            self.assertIsNone(verbose.read_boot_args())
        with mock.patch.object(verbose.subprocess, 'run') as run:
            verbose.write_boot_args('alpha beta -v')
            verbose.write_boot_args(None)
            self.assertEqual(run.call_args_list, [
                mock.call([verbose.NVRAM, 'boot-args=alpha beta -v'], check=True),
                mock.call([verbose.NVRAM, '-d', 'boot-args'], check=True),
            ])

    def test_receipt_is_private_and_pins_the_exact_round_trip(self):
        with tempfile.TemporaryDirectory() as directory:
            receipt = Path(directory) / 'out' / 'installer' / 'verbose.json'
            original_lstat = Path.lstat

            def root_owned_lstat(path, *args, **kwargs):
                info = original_lstat(path, *args, **kwargs)
                if path != receipt:
                    return info
                return SimpleNamespace(st_mode=info.st_mode, st_uid=0,
                                       st_dev=info.st_dev, st_ino=info.st_ino)

            with (mock.patch.object(verbose, 'RECEIPT', receipt),
                  mock.patch.object(verbose.os, 'fchown'),
                  mock.patch.object(Path, 'lstat', root_owned_lstat)):
                record = verbose._write_receipt('alpha beta', 'alpha beta -v')
                self.assertEqual(record['original'], 'alpha beta')
                self.assertEqual(record['modified'], 'alpha beta -v')
                self.assertEqual(stat.S_IMODE(original_lstat(receipt).st_mode), 0o600)
                self.assertEqual(verbose._read_receipt()['test_group_uuid'],
                                 verbose.volume.TEST_GROUP)
                verbose._delete_receipt()
                self.assertFalse(receipt.exists())

    def test_enable_then_restore_requires_unchanged_recorded_value(self):
        state = {'args': 'alpha beta', 'receipt': None}

        def write_receipt(original, modified):
            state['receipt'] = {'original': original, 'modified': modified}
            return state['receipt']

        def delete_receipt():
            value = state['receipt']
            state['receipt'] = None
            return value

        with (mock.patch.object(verbose.volume, 'container'),
              mock.patch.object(verbose.os, 'geteuid', return_value=0),
              mock.patch.object(verbose, 'read_boot_args',
                                side_effect=lambda: state['args']),
              mock.patch.object(verbose, 'write_boot_args',
                                side_effect=lambda value: state.__setitem__('args', value)) as writer,
              mock.patch.object(verbose, '_read_receipt',
                                side_effect=lambda: state['receipt']),
              mock.patch.object(verbose, '_write_receipt', side_effect=write_receipt),
              mock.patch.object(verbose, '_delete_receipt', side_effect=delete_receipt)):
            self.assertEqual(verbose.plan()['state'], 'ready-to-enable')
            self.assertEqual(verbose.enable()['state'], 'enabled-by-this-tool')
            self.assertEqual(state['args'], 'alpha beta -v')
            state['args'] = 'alpha beta -v third_party=1'
            with self.assertRaisesRegex(ValueError, 'conflict'):
                verbose.restore()
            self.assertEqual(writer.call_count, 1)
            state['args'] = 'alpha beta -v'
            self.assertEqual(verbose.restore()['state'], 'ready-to-enable')
            self.assertEqual(state['args'], 'alpha beta')
            self.assertIsNone(state['receipt'])
            self.assertEqual(writer.call_count, 2)

    def test_refuses_foreign_verbose_or_unprivileged_mutation(self):
        with (mock.patch.object(verbose.volume, 'container'),
              mock.patch.object(verbose, 'read_boot_args', return_value='existing -v'),
              mock.patch.object(verbose, '_read_receipt', return_value=None),
              mock.patch.object(verbose.os, 'geteuid', return_value=0),
              mock.patch.object(verbose, 'write_boot_args') as write):
            self.assertEqual(verbose.plan()['state'], 'preexisting-verbose')
            with self.assertRaisesRegex(ValueError, 'preexisting-verbose'):
                verbose.enable()
            write.assert_not_called()
        with mock.patch.object(verbose.os, 'geteuid', return_value=501):
            with self.assertRaises(PermissionError):
                verbose.enable()
            with self.assertRaises(PermissionError):
                verbose.restore()

    def test_nonroot_plan_reports_private_receipt_without_reading_it(self):
        with (mock.patch.object(verbose.volume, 'container'),
              mock.patch.object(verbose, 'read_boot_args', return_value='alpha -v'),
              mock.patch.object(verbose, '_read_receipt',
                                side_effect=PermissionError('private receipt'))):
            result = verbose.plan()
        self.assertEqual(result['state'], 'receipt-requires-root')
        self.assertEqual(result['receipt'], str(verbose.RECEIPT))
        self.assertFalse(result['ready_to_enable'])
        self.assertFalse(result['ready_to_restore'])
        self.assertNotIn('original', result)
        self.assertNotIn('modified', result)


if __name__ == '__main__':
    unittest.main()
