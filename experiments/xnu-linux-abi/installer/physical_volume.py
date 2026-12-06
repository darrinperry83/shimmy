#!/usr/bin/env python3
"""Inspect or explicitly create the dedicated physical Arch APFSX volume.

This tool is bound to the Mac14,5 RDXNU-Test APFS container. Its default action
is read-only. It never erases, repurposes, or mounts an existing unrecorded
volume, and it does not alter boot policy or the macOS System/Data volumes.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import uuid

ABI = Path(__file__).resolve().parent.parent
OUT = ABI / 'out/installer'
MANIFEST = OUT / 'physical-volume.json'
EVIDENCE = Path(__file__).with_name('evidence.json')
MODEL = 'Mac14,5'
BUILD = '25F80'
CONTAINER_UUID = '71CB02F7-8FE9-453F-85EA-C6E801ADF9EE'
PRIMARY_GROUP = 'F2C21AC6-7A67-4AE1-9A4E-16CF9399EE90'
TEST_GROUP = 'ABE5A23B-AF88-4032-8A51-4EF19A07708E'
TEST_SYSTEM = 'E29F545F-30D6-4978-81A7-A3117E41FD9B'
NAME = 'RDXNUArch'
HOST_MOUNT = Path('/Volumes/RDXNUArch')
BOOT_MOUNT = '/rdxnu/arch-root'
MIN_FREE = 10 * 1024**3


def command(*args):
    return subprocess.check_output(args, text=True).strip()


def diskutil(*args):
    return plistlib.loads(subprocess.check_output(['/usr/sbin/diskutil', *args]))


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def artifact():
    pinned = json.loads(EVIDENCE.read_text())['root_artifact']
    archive = ABI / pinned['root_archive']
    if not archive.is_file() or archive.is_symlink():
        raise ValueError(f'pinned Arch archive missing or unsafe: {archive}')
    if not re.fullmatch(r'[0-9a-f]{64}', pinned['archive_sha256']):
        raise ValueError('invalid pinned Arch archive digest')
    return archive, pinned


def machine():
    if command('/usr/sbin/sysctl', '-n', 'kern.hv_vmm_present') != '0':
        raise ValueError('physical Apple silicon is required')
    if command('/usr/sbin/sysctl', '-n', 'hw.model') != MODEL:
        raise ValueError('this is not the recorded Mac model')
    if command('/usr/bin/sw_vers', '-buildVersion') != BUILD:
        raise ValueError('host macOS build differs from the pinned boot assets')


def expected_volume(path, volume_uuid, group):
    info = diskutil('info', '-plist', str(path))
    if (info.get('VolumeUUID') != volume_uuid or
            info.get('APFSVolumeGroupID') != group or
            info.get('MountPoint') != str(path)):
        raise ValueError(f'unexpected APFS volume at {path}')
    return info


def container():
    machine()
    booted = diskutil('info', '-plist', '/')
    if booted.get('APFSVolumeGroupID') != PRIMARY_GROUP:
        raise ValueError('run from the primary macOS installation')
    system = expected_volume(Path('/Volumes/RDXNU-Test'), TEST_SYSTEM, TEST_GROUP)
    data = expected_volume(Path('/Volumes/RDXNU-Test - Data'), TEST_GROUP, TEST_GROUP)
    if (system.get('APFSContainerReference') != data.get('APFSContainerReference') or
            system.get('APFSContainerReference') != booted.get('APFSContainerReference')):
        raise ValueError('primary and RDXNU volumes are not in the same container')
    found = [item for item in diskutil('apfs', 'list', '-plist')['Containers']
             if item.get('APFSContainerUUID') == CONTAINER_UUID]
    if len(found) != 1 or found[0]['ContainerReference'] != system['APFSContainerReference']:
        raise ValueError('recorded APFS container is missing or changed')
    volumes = found[0]['Volumes']
    members = {(item['APFSVolumeUUID'], tuple(item.get('Roles', []))) for item in volumes}
    if ((TEST_SYSTEM, ('System',)) not in members or
            (TEST_GROUP, ('Data',)) not in members or
            not any(item['APFSVolumeUUID'] == PRIMARY_GROUP and
                    item.get('Roles') == ['Data'] for item in volumes)):
        raise ValueError('expected macOS and RDXNU volume roles are missing')
    return found[0]


def validate_record(record, current):
    _, pinned = artifact()
    if (record.get('schema') != 1 or
            record.get('model') != MODEL or
            record.get('build') != BUILD or
            record.get('container_uuid') != CONTAINER_UUID or
            record.get('target_group') != TEST_GROUP or
            record.get('name') != NAME or
            record.get('archive_sha256') != pinned['archive_sha256'] or
            record.get('host_mountpoint') != str(HOST_MOUNT) or
            record.get('boot_mountpoint') != BOOT_MOUNT):
        raise ValueError('physical Arch volume record does not match this target')
    if record.get('state') != 'created' or not record.get('case_probe_pass'):
        raise ValueError('physical Arch volume creation was not completed')
    try:
        volume_uuid = str(uuid.UUID(record['volume_uuid'])).upper()
    except (KeyError, TypeError, ValueError) as error:
        raise ValueError('invalid recorded Arch volume UUID') from error
    if volume_uuid != record['volume_uuid']:
        raise ValueError('noncanonical recorded Arch volume UUID')
    matches = [item for item in current['Volumes'] if item['APFSVolumeUUID'] == volume_uuid]
    if len(matches) != 1 or matches[0]['Name'] != NAME or matches[0].get('Roles'):
        raise ValueError('recorded Arch volume is absent, renamed, or assigned a role')
    return volume_uuid


def verify(record, current=None):
    current = current or container()
    volume_uuid = validate_record(record, current)
    info = diskutil('info', '-plist', volume_uuid)
    path_info = diskutil('info', '-plist', str(HOST_MOUNT))
    for item in (info, path_info):
        if (item.get('VolumeUUID') != volume_uuid or
                item.get('APFSContainerReference') != current['ContainerReference'] or
                item.get('MountPoint') != str(HOST_MOUNT) or
                item.get('FilesystemType') != 'apfs' or
                'case-sensitive' not in item.get('FilesystemUserVisibleName', '').lower() or
                item.get('APFSVolumeGroupID') or
                not item.get('GlobalPermissionsEnabled') or
                not item.get('WritableVolume')):
            raise ValueError('Arch root must be the recorded, mounted, writable APFSX volume')
    if HOST_MOUNT.is_symlink() or not HOST_MOUNT.is_dir():
        raise ValueError('Arch mountpoint is missing or a symlink')
    return info


def write_record(record):
    OUT.mkdir(parents=True, exist_ok=True)
    # Exclusive creation for the initial intent; a partial attempt is never
    # silently resumed or adopted by name.
    with MANIFEST.open('x') as stream:
        json.dump(record, stream, indent=2)
        stream.write('\n')


def replace_record(record):
    temporary = MANIFEST.with_suffix('.json.tmp')
    if temporary.exists():
        raise ValueError('stale physical volume record transaction')
    with temporary.open('x') as stream:
        json.dump(record, stream, indent=2)
        stream.write('\n')
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(MANIFEST)


def case_probe():
    probe = HOST_MOUNT / ('.rdxnu-case-' + uuid.uuid4().hex)
    probe.mkdir(mode=0o700)
    try:
        upper, lower = probe / 'Case', probe / 'case'
        upper.touch(exist_ok=False)
        lower.touch(exist_ok=False)
        if upper.stat().st_ino == lower.stat().st_ino:
            raise ValueError('Arch volume aliases differently cased names')
    finally:
        for item in probe.iterdir():
            item.unlink()
        probe.rmdir()


def create(current):
    if os.geteuid() != 0:
        raise PermissionError('creating a physical APFS volume requires root')
    if current['CapacityFree'] < MIN_FREE:
        raise ValueError('less than 10 GiB remains in the APFS container')
    if HOST_MOUNT.exists() or HOST_MOUNT.is_symlink():
        raise ValueError('reserved Arch mountpoint already exists')
    archive, metadata = artifact()
    if digest(archive) != metadata['archive_sha256']:
        raise ValueError('pinned Arch archive changed')
    before = {item['APFSVolumeUUID'] for item in current['Volumes']}
    intent = dict(schema=1, state='creating', model=MODEL, build=BUILD,
                  container_uuid=CONTAINER_UUID, target_group=TEST_GROUP,
                  name=NAME, host_mountpoint=str(HOST_MOUNT),
                  boot_mountpoint=BOOT_MOUNT, archive_sha256=metadata['archive_sha256'],
                  case_probe_pass=False)
    write_record(intent)
    subprocess.run(['/usr/sbin/diskutil', 'apfs', 'addVolume',
                    current['ContainerReference'], 'APFSX', NAME], check=True)
    after = container()
    created = [item for item in after['Volumes'] if item['APFSVolumeUUID'] not in before]
    if len(created) != 1 or created[0]['Name'] != NAME or created[0].get('Roles'):
        raise ValueError('unexpected APFS volume creation; inspect before continuing')
    intent['volume_uuid'] = created[0]['APFSVolumeUUID']
    subprocess.run(['/usr/sbin/diskutil', 'enableOwnership', intent['volume_uuid']], check=True)
    intent['state'] = 'created'
    intent['case_probe_pass'] = True
    verify(intent, after)
    case_probe()
    replace_record(intent)
    return intent


def inspect(create_requested=False):
    current = container()
    if MANIFEST.is_symlink():
        raise ValueError('physical Arch volume record must not be a symlink')
    if MANIFEST.exists():
        record = json.loads(MANIFEST.read_text())
        if create_requested:
            raise ValueError('physical Arch volume already has a record')
        info = verify(record, current)
        return dict(record, verified=True, device=info['DeviceIdentifier'])
    if any(item['Name'] == NAME for item in current['Volumes']):
        raise ValueError('unrecorded volume has the reserved Arch name; refusing adoption')
    plan = dict(schema=1, action='create' if create_requested else 'plan only',
                model=MODEL, build=BUILD, container_uuid=CONTAINER_UUID,
                target_group=TEST_GROUP, name=NAME,
                host_mountpoint=str(HOST_MOUNT), boot_mountpoint=BOOT_MOUNT,
                container_free=current['CapacityFree'])
    if create_requested:
        return dict(create(current), verified=True)
    return plan


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--create', action='store_true',
                        help='explicitly create one APFSX volume in the verified container')
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.create), indent=2))
    except (KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Physical Arch volume check failed: {error}\n')


if __name__ == '__main__':
    main()
