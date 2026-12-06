#!/usr/bin/env python3
"""Guard checks for the isolated cache flag plan and explicit attempt."""

import errno
from pathlib import Path
import plistlib
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import restore_restricted_cache_flags as flags


class RestrictedCacheFlagTests(unittest.TestCase):
    def test_pinned_cache_plan_classifies_missing_partial_and_verified(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / 'source'
            target = Path(temporary) / 'target'
            source.mkdir()
            target.mkdir()
            pinned = []
            target_flags = {}
            for index in range(flags.EXPECTED_COUNT):
                name = f'dyld_shared_cache_arm64e.{index:02d}'
                (source / name).write_bytes(b'x')
                path = target / 'System/Library/dyld' / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'x')
                path.chmod(0o644)
                pinned.append((name, source / name,
                               flags.CACHE_PREFIX + name, 1, 'a' * 64))
                target_flags[path] = 0
            staged = {
                'target_system_volume': str(target),
                'target_system_uuid': flags.volume.TEST_SYSTEM,
                'target_group_uuid': flags.volume.TEST_GROUP,
                'container_uuid': flags.volume.CONTAINER_UUID,
                'stage_receipts': 'verified',
                'source_handoff_verified': True,
                'target_system_writable': False,
                'assets': [{'destination': item[2], 'size': 1,
                            'sha256': 'a' * 64, 'target_status': 'verified'}
                           for item in pinned],
            }
            original = Path.lstat
            source_files = {item[1] for item in pinned}

            def lstat(path, *args, **kwargs):
                info = original(path, *args, **kwargs)
                result = dict(st_mode=info.st_mode, st_uid=0, st_gid=0,
                              st_size=info.st_size, st_dev=info.st_dev,
                              st_ino=info.st_ino, st_flags=0)
                if path in source_files:
                    result['st_flags'] = flags.RESTRICTED | 0x20
                if path in target_flags:
                    result['st_flags'] = target_flags[path]
                return SimpleNamespace(**result)

            with (mock.patch.object(flags.runtime, 'STUB', target),
                  mock.patch.object(flags.runtime, 'CRYPTEX_DYLD', source),
                  mock.patch.object(flags, 'CACHE_FILES', tuple(pinned)),
                  mock.patch.object(flags.stage, 'inspect', return_value=staged),
                  mock.patch.object(flags.stage, 'system_mount_state',
                                    return_value=({'ContainerReference': 'disk9'}, False)),
                  mock.patch.object(flags.volume, 'expected_volume',
                                    return_value={'APFSContainerReference': 'disk9'}),
                  mock.patch.object(Path, 'lstat', autospec=True, side_effect=lstat)):
                ready = flags.inspect()
                self.assertEqual(ready['state'], 'ready-to-attempt')
                self.assertTrue(ready['ready_to_attempt'])
                target_flags[next(iter(target_flags))] = flags.RESTRICTED
                self.assertEqual(flags.inspect()['state'], 'partial-or-conflict')
                for path in target_flags:
                    target_flags[path] = flags.RESTRICTED
                self.assertEqual(flags.inspect()['state'], 'verified')

    def test_apply_requires_root_before_any_runtime_check(self):
        with (mock.patch.object(flags.os, 'geteuid', return_value=501),
              mock.patch.object(flags, 'inspect') as inspect):
            with self.assertRaises(PermissionError):
                flags.apply()
            inspect.assert_not_called()

    def test_apply_restores_read_only_when_flag_setting_fails(self):
        item = {'name': 'cache', 'device': 1, 'inode': 2,
                'size': 1, 'mode': 0o644}
        before = {'state': 'ready-to-attempt', 'target_system_writable': False,
                  'files': [item]}
        writable = {'state': 'writable-unmodified',
                    'target_system_writable': True, 'files': [item]}
        metadata = SimpleNamespace(st_mode=stat.S_IFREG | 0o644, st_dev=1,
                                   st_ino=2, st_size=1, st_uid=0, st_gid=0,
                                   st_flags=0)
        with (mock.patch.object(flags.os, 'geteuid', return_value=0),
              mock.patch.object(flags, 'inspect',
                                side_effect=[before, writable, writable]),
              mock.patch.object(flags.stage, 'verified_system_writable'),
              mock.patch.object(flags.subprocess, 'run',
                                return_value=subprocess.CompletedProcess([], 0)),
              mock.patch.object(flags, 'open_targets', return_value=[(19, item)]),
              mock.patch.object(flags, 'set_restricted',
                                side_effect=OSError(errno.EPERM, 'not permitted')),
              mock.patch.object(flags.os, 'fstat', return_value=metadata),
              mock.patch.object(flags.os, 'close'),
              mock.patch.object(flags.stage, 'system_mount_state',
                                return_value=({}, True)),
              mock.patch.object(flags.stage, 'remount_system_read_only') as restore):
            with self.assertRaisesRegex(RuntimeError, 'rollback verified'):
                flags.apply()
            restore.assert_called_once()

    def test_mid_loop_failure_clears_earlier_flag_before_read_only_restore(self):
        first = {'name': 'cache-1', 'device': 1, 'inode': 2,
                 'size': 1, 'mode': 0o644}
        second = {'name': 'cache-2', 'device': 1, 'inode': 3,
                  'size': 1, 'mode': 0o644}
        before = {'state': 'ready-to-attempt', 'target_system_writable': False,
                  'files': [first, second]}
        writable = {'state': 'writable-unmodified',
                    'target_system_writable': True, 'files': [first, second]}
        live_flags = {19: 0, 20: 0}

        def fstat(fd):
            item = first if fd == 19 else second
            return SimpleNamespace(st_mode=stat.S_IFREG | 0o644,
                                   st_dev=item['device'], st_ino=item['inode'],
                                   st_size=1, st_uid=0, st_gid=0,
                                   st_flags=live_flags[fd])

        def set_flag(fd):
            if fd == 19:
                live_flags[fd] = flags.RESTRICTED
            else:
                raise OSError(errno.EPERM, 'second cache denied')

        def clear_flag(fd, value):
            self.assertEqual((fd, value), (19, 0))
            live_flags[fd] = 0

        with (mock.patch.object(flags.os, 'geteuid', return_value=0),
              mock.patch.object(flags, 'inspect',
                                side_effect=[before, writable, writable]),
              mock.patch.object(flags.stage, 'verified_system_writable'),
              mock.patch.object(flags.subprocess, 'run',
                                return_value=subprocess.CompletedProcess([], 0)),
              mock.patch.object(flags, 'open_targets',
                                return_value=[(19, first), (20, second)]),
              mock.patch.object(flags, 'set_restricted', side_effect=set_flag),
              mock.patch.object(flags, 'native_fchflags',
                                side_effect=clear_flag) as clear,
              mock.patch.object(flags.os, 'fstat', side_effect=fstat),
              mock.patch.object(flags.os, 'close'),
              mock.patch.object(flags.stage, 'system_mount_state',
                                return_value=({}, True)),
              mock.patch.object(flags.stage, 'remount_system_read_only') as restore):
            with self.assertRaisesRegex(RuntimeError,
                                        'rollback verified \\(1 flags cleared\\)'):
                flags.apply()
        self.assertEqual(live_flags, {19: 0, 20: 0})
        clear.assert_called_once_with(19, 0)
        restore.assert_called_once()

    def test_rollback_failure_is_reported_and_read_only_restore_is_attempted(self):
        item = {'name': 'cache', 'device': 1, 'inode': 2,
                'size': 1, 'mode': 0o644}
        before = {'state': 'ready-to-attempt', 'target_system_writable': False,
                  'files': [item]}
        writable = {'state': 'writable-unmodified',
                    'target_system_writable': True, 'files': [item]}
        live = {'flags': 0}

        def fstat(_fd):
            return SimpleNamespace(st_mode=stat.S_IFREG | 0o644,
                                   st_dev=1, st_ino=2, st_size=1,
                                   st_uid=0, st_gid=0, st_flags=live['flags'])

        def partial_set(_fd):
            live['flags'] = flags.RESTRICTED
            raise OSError(errno.EPERM, 'setter reported error after mutation')

        with (mock.patch.object(flags.os, 'geteuid', return_value=0),
              mock.patch.object(flags, 'inspect', side_effect=[before, writable]),
              mock.patch.object(flags.stage, 'verified_system_writable'),
              mock.patch.object(flags.subprocess, 'run',
                                return_value=subprocess.CompletedProcess([], 0)),
              mock.patch.object(flags, 'open_targets', return_value=[(19, item)]),
              mock.patch.object(flags, 'set_restricted', side_effect=partial_set),
              mock.patch.object(flags, 'native_fchflags',
                                side_effect=OSError(errno.EPERM, 'clear denied')),
              mock.patch.object(flags.os, 'fstat', side_effect=fstat),
              mock.patch.object(flags.os, 'close'),
              mock.patch.object(flags.stage, 'system_mount_state',
                                return_value=({}, True)),
              mock.patch.object(flags.stage, 'remount_system_read_only') as restore):
            with self.assertRaisesRegex(RuntimeError, 'rollback incomplete'):
                flags.apply()
        self.assertEqual(live['flags'], flags.RESTRICTED)
        restore.assert_called_once()

    def test_set_restricted_is_fd_bound_and_verifies_result(self):
        with (mock.patch.object(flags.os, 'fstat',
                                side_effect=[SimpleNamespace(st_flags=0),
                                             SimpleNamespace(st_flags=flags.RESTRICTED)]),
              mock.patch.object(flags, 'native_fchflags') as change):
            flags.set_restricted(37)
        change.assert_called_once_with(37, flags.RESTRICTED)

    def test_scratch_probe_requires_root_before_creating_image(self):
        with (mock.patch.object(flags.os, 'geteuid', return_value=501),
              mock.patch.object(flags.tempfile, 'mkdtemp') as make):
            with self.assertRaises(PermissionError):
                flags.probe()
            make.assert_not_called()

    def test_scratch_probe_detaches_and_deletes_image_on_flag_denial(self):
        with tempfile.TemporaryDirectory() as temporary:
            scratch = Path(temporary)
            current = {'mount': None, 'flags': 0}
            real_fstat = flags.os.fstat
            commands = []

            def run(command, **_kwargs):
                commands.append(command)
                if command[1] == 'create':
                    Path(command[-1]).write_bytes(b'image')
                elif command[1] == 'detach':
                    (current['mount'] / 'empty').unlink()
                else:
                    raise AssertionError(command)
                return subprocess.CompletedProcess(command, 0)

            def attach(command):
                current['mount'] = Path(command[command.index('-mountpoint') + 1])
                return plistlib.dumps({'system-entities': [{
                    'mount-point': str(current['mount']),
                    'dev-entry': '/dev/disk99s1'}]})

            def diskutil(*_args):
                return {'DeviceIdentifier': 'disk99s1',
                        'MountPoint': str(current['mount']),
                        'FilesystemName': 'APFS', 'WritableVolume': True,
                        'GlobalPermissionsEnabled': True,
                        'VolumeName': 'RDXNUFlagProbe'}

            def fstat(fd):
                info = real_fstat(fd)
                return SimpleNamespace(st_mode=info.st_mode, st_uid=0,
                                       st_gid=0,
                                       st_size=info.st_size,
                                       st_flags=current['flags'])

            with (mock.patch.object(flags, 'PROBE_DIR', scratch),
                  mock.patch.object(flags.os, 'geteuid', return_value=0),
                  mock.patch.object(flags.volume, 'machine'),
                  mock.patch.object(flags.subprocess, 'run', side_effect=run),
                  mock.patch.object(flags.subprocess, 'check_output',
                                    side_effect=attach),
                  mock.patch.object(flags.volume, 'diskutil',
                                    side_effect=diskutil),
                  mock.patch.object(flags.os, 'fstat', side_effect=fstat),
                  mock.patch.object(flags, 'set_restricted',
                                    side_effect=OSError(errno.EPERM, 'denied')),
                  mock.patch.object(flags.os.path, 'ismount', return_value=False)):
                result = flags.probe()
            self.assertEqual(result['state'], 'set-denied')
            self.assertTrue(result['detached'])
            self.assertTrue(result['image_removed'])
            self.assertEqual(list(scratch.iterdir()), [])
            self.assertEqual([command[1] for command in commands],
                             ['create', 'detach'])


if __name__ == '__main__':
    unittest.main()
