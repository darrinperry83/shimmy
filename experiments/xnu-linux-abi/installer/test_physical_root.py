#!/usr/bin/env python3
"""Safety checks for physical Arch volume creation and root handoff."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import physical_volume as volume
import prepare_physical_root as root


class PhysicalRootTests(unittest.TestCase):
    def setUp(self):
        self.pinned = json.loads(volume.EVIDENCE.read_text())['root_artifact']
        self.record = dict(schema=1, state='created', model=volume.MODEL,
                           build=volume.BUILD, container_uuid=volume.CONTAINER_UUID,
                           target_group=volume.TEST_GROUP, name=volume.NAME,
                           host_mountpoint=str(volume.HOST_MOUNT),
                           boot_mountpoint=volume.BOOT_MOUNT,
                           archive_sha256=self.pinned['archive_sha256'],
                           case_probe_pass=True,
                           volume_uuid='12345678-1234-4234-9234-123456789ABC')
        self.container = dict(ContainerReference='disk9', Volumes=[dict(
            APFSVolumeUUID=self.record['volume_uuid'], Name=volume.NAME, Roles=[])])

    def test_handoff_has_fixed_boot_identity(self):
        self.assertEqual(root.handoff_text(self.record, self.pinned),
                         'RDXNU_ARCH_ROOT_V1\n'
                         'container_uuid=71CB02F7-8FE9-453F-85EA-C6E801ADF9EE\n'
                         'volume_uuid=12345678-1234-4234-9234-123456789ABC\n'
                         'mount_path=/rdxnu/arch-root\n'
                         'archive_sha256=647f73a696cfd7a0c364303ee383ba22a92dea1e0db0c95e5c4b0a636cc181ae\n')

    def test_record_rejects_wrong_identity_and_roles(self):
        self.assertEqual(volume.validate_record(self.record, self.container),
                         self.record['volume_uuid'])
        changed = dict(self.record, archive_sha256='0' * 64)
        with self.assertRaisesRegex(ValueError, 'does not match'):
            volume.validate_record(changed, self.container)
        changed = dict(self.container, Volumes=[dict(
            APFSVolumeUUID=self.record['volume_uuid'], Name=volume.NAME,
            Roles=['System'])])
        with self.assertRaisesRegex(ValueError, 'assigned a role'):
            volume.validate_record(self.record, changed)

    def test_mount_verifier_rejects_unmounted_directory_fallback(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            current = dict(self.record, host_mountpoint=str(path))
            good = dict(VolumeUUID=current['volume_uuid'],
                        APFSContainerReference='disk9', MountPoint=str(path),
                        FilesystemType='apfs',
                        FilesystemUserVisibleName='APFS (Case-sensitive)',
                        APFSVolumeGroupID=None,
                        GlobalPermissionsEnabled=True, WritableVolume=True)
            with (mock.patch.object(volume, 'HOST_MOUNT', path),
                  mock.patch.object(volume, 'diskutil', side_effect=[good,
                      dict(good, VolumeUUID=volume.TEST_GROUP)])):
                with self.assertRaisesRegex(ValueError, 'recorded, mounted'):
                    volume.verify(current, self.container)

    def test_root_verification_requires_arch_interpreter_link(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            (path / 'var/lib/pacman/local').mkdir(parents=True)
            artifact = dict(required_files={}, package_count=0)
            with mock.patch.object(volume, 'HOST_MOUNT', path):
                with self.assertRaisesRegex(ValueError, 'interpreter /lib link'):
                    root.required_files(artifact)
                (path / 'lib').symlink_to('usr/lib')
                self.assertEqual(root.required_files(artifact), 0)

    def test_creation_and_deployment_require_root_before_writes(self):
        with (mock.patch.object(volume.os, 'geteuid', return_value=501),
              mock.patch.object(volume.subprocess, 'run') as run,
              mock.patch.object(volume, 'write_record') as write):
            with self.assertRaises(PermissionError):
                volume.create(dict(CapacityFree=volume.MIN_FREE,
                                   ContainerReference='disk9', Volumes=[]))
            run.assert_not_called()
            write.assert_not_called()
        with (mock.patch.object(root.os, 'geteuid', return_value=501),
              mock.patch.object(root.subprocess, 'run') as run,
              mock.patch.object(root, 'write_new_json') as write):
            with self.assertRaises(PermissionError):
                root.deploy(self.record, Path('/invalid'), self.pinned)
            run.assert_not_called()
            write.assert_not_called()


if __name__ == '__main__':
    unittest.main()
