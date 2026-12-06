#!/usr/bin/env python3
"""Verify or explicitly deploy the pinned Arch installer root on physical APFSX.

The default action reads only. --deploy requires root and the independently
recorded RDXNUArch volume. A partial extraction is never retried or treated as
bootable. The generated handoff is copied to the boot System volume only by a
separate, identity-checked staging operation.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

import physical_volume as volume

OUT = volume.OUT
RECORD = OUT / 'physical-root.json'
MARKER = volume.HOST_MOUNT / '.rdxnu-root-deployment.json'
HANDOFF = OUT / 'physical-root-handoff.conf'
HANDOFF_RECEIPT = OUT / 'physical-root-handoff-receipt.json'
BOOT_HANDOFF = '/rdxnu/physical-root-handoff.conf'
BUILD_MARKERS = ('.dockerenv', '.dockerinit', 'run/.containerenv')
IGNORED_EMPTY_VOLUME_ENTRIES = {'.fseventsd', '.Spotlight-V100', '.Trashes'}


def write_new_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('x') as stream:
        json.dump(data, stream, indent=2)
        stream.write('\n')
        stream.flush()
        os.fsync(stream.fileno())


def replace_json(path, data):
    temporary = path.with_name(path.name + '.tmp')
    if temporary.exists():
        raise ValueError(f'stale transaction file: {temporary}')
    with temporary.open('x') as stream:
        json.dump(data, stream, indent=2)
        stream.write('\n')
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)


def pinned_archive():
    archive, artifact = volume.artifact()
    if volume.digest(archive) != artifact['archive_sha256']:
        raise ValueError('pinned Arch installer archive changed')
    return archive, artifact


def record_identity(record, vol, artifact):
    if (record.get('schema') != 1 or
            record.get('volume_uuid') != vol['volume_uuid'] or
            record.get('container_uuid') != volume.CONTAINER_UUID or
            record.get('archive_sha256') != artifact['archive_sha256'] or
            record.get('host_mountpoint') != str(volume.HOST_MOUNT) or
            record.get('boot_mountpoint') != volume.BOOT_MOUNT):
        raise ValueError('root deployment receipt does not match the recorded volume and archive')


def required_files(artifact):
    root = volume.HOST_MOUNT
    interpreter_link = root / 'lib'
    if (not interpreter_link.is_symlink() or
            interpreter_link.readlink() != Path('usr/lib')):
        raise ValueError('Arch ELF interpreter /lib link is missing or changed')
    for relative, expected in artifact['required_files'].items():
        path = root / relative
        if path.is_symlink() or not path.is_file() or volume.digest(path) != expected['sha256']:
            raise ValueError(f'Arch root file is missing or changed: {relative}')
        stat = path.stat()
        if (stat.st_uid != expected['uid'] or stat.st_gid != expected['gid'] or
                stat.st_mode & 0o7777 != int(expected['mode'], 8)):
            raise ValueError(f'Arch root owner or mode changed: {relative}')
    database = root / 'var/lib/pacman/local'
    if database.is_symlink() or not database.is_dir():
        raise ValueError('Arch package database is missing or unsafe')
    count = sum(item.is_dir() and not item.is_symlink() for item in database.iterdir())
    if count != artifact['package_count']:
        raise ValueError('Arch package database count differs from pinned archive')
    for relative in BUILD_MARKERS:
        path = root / relative
        if path.exists() or path.is_symlink():
            raise ValueError(f'container build marker remains in deployed root: {relative}')
    return count


def remove_build_markers():
    root = volume.HOST_MOUNT
    removed = []
    for relative in BUILD_MARKERS:
        path = root / relative
        if not path.exists() and not path.is_symlink():
            continue
        if (path.is_symlink() or not path.is_file() or
                path.stat().st_size != 0 or path.stat().st_uid != 0 or
                path.stat().st_gid != 0):
            raise ValueError(f'unexpected build marker; refusing removal: {relative}')
        path.unlink()
        removed.append(relative)
    return removed


def handoff_text(vol, artifact):
    return ('RDXNU_ARCH_ROOT_V1\n'
            f'container_uuid={volume.CONTAINER_UUID}\n'
            f'volume_uuid={vol["volume_uuid"]}\n'
            f'mount_path={volume.BOOT_MOUNT}\n'
            f'archive_sha256={artifact["archive_sha256"]}\n')


def verify_handoff(vol, artifact):
    expected = handoff_text(vol, artifact).encode('ascii')
    if not HANDOFF.is_file() or HANDOFF.is_symlink() or HANDOFF.read_bytes() != expected:
        raise ValueError('physical boot handoff file is missing or changed')
    receipt = json.loads(HANDOFF_RECEIPT.read_text())
    if (receipt.get('schema') != 1 or receipt.get('source') != str(HANDOFF) or
            receipt.get('destination') != BOOT_HANDOFF or
            receipt.get('sha256') != hashlib.sha256(expected).hexdigest() or
            receipt.get('volume_uuid') != vol['volume_uuid'] or
            receipt.get('container_uuid') != volume.CONTAINER_UUID or
            receipt.get('archive_sha256') != artifact['archive_sha256']):
        raise ValueError('physical boot handoff receipt is missing or changed')
    return receipt


def publish_handoff(vol, artifact):
    data = handoff_text(vol, artifact).encode('ascii')
    with HANDOFF.open('xb') as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    receipt = dict(schema=1, source=str(HANDOFF), destination=BOOT_HANDOFF,
                   sha256=hashlib.sha256(data).hexdigest(),
                   volume_uuid=vol['volume_uuid'], container_uuid=volume.CONTAINER_UUID,
                   archive_sha256=artifact['archive_sha256'])
    write_new_json(HANDOFF_RECEIPT, receipt)
    return receipt


def verify_deployment(vol, artifact):
    if not RECORD.is_file() or RECORD.is_symlink():
        raise ValueError('physical root deployment receipt is missing or unsafe')
    record = json.loads(RECORD.read_text())
    record_identity(record, vol, artifact)
    if record.get('state') != 'deployed':
        raise ValueError('Arch root deployment did not complete')
    count = required_files(artifact)
    if record.get('package_database_count') != count or record.get('required_files_verified') != len(artifact['required_files']):
        raise ValueError('Arch root verification counts changed')
    if not MARKER.is_file() or MARKER.is_symlink() or json.loads(MARKER.read_text()) != record:
        raise ValueError('Arch root deployment marker is missing or changed')
    handoff = verify_handoff(vol, artifact)
    return dict(record, verified=True, handoff_sha256=handoff['sha256'])


def deploy(vol, archive, artifact):
    if os.geteuid() != 0:
        raise PermissionError('deploying the physical Arch root requires root')
    if RECORD.exists() or RECORD.is_symlink() or MARKER.exists() or MARKER.is_symlink():
        raise ValueError('an Arch deployment or partial deployment already exists')
    if HANDOFF.exists() or HANDOFF.is_symlink() or HANDOFF_RECEIPT.exists() or HANDOFF_RECEIPT.is_symlink():
        raise ValueError('a physical boot handoff or partial handoff already exists')
    entries = {item.name for item in volume.HOST_MOUNT.iterdir()}
    if entries - IGNORED_EMPTY_VOLUME_ENTRIES:
        raise ValueError('Arch volume contains files; refusing to extract over them')
    receipt = dict(schema=1, state='extracting', volume_uuid=vol['volume_uuid'],
                   container_uuid=volume.CONTAINER_UUID,
                   host_mountpoint=str(volume.HOST_MOUNT),
                   boot_mountpoint=volume.BOOT_MOUNT,
                   archive_sha256=artifact['archive_sha256'],
                   package_database_count=0, required_files_verified=0)
    write_new_json(RECORD, receipt)
    volume.verify(vol)
    subprocess.run(['/usr/bin/tar', '--numeric-owner', '-xpf', str(archive),
                    '-C', str(volume.HOST_MOUNT)], check=True)
    volume.verify(vol)
    removed = remove_build_markers()
    count = required_files(artifact)
    receipt.update(state='deployed', package_database_count=count,
                   required_files_verified=len(artifact['required_files']),
                   removed_container_build_markers=removed)
    write_new_json(MARKER, receipt)
    replace_json(RECORD, receipt)
    publish_handoff(vol, artifact)
    return verify_deployment(vol, artifact)


def inspect(deploy_requested=False):
    archive, artifact = pinned_archive()
    if volume.MANIFEST.is_symlink():
        raise ValueError('physical Arch volume record must not be a symlink')
    if not volume.MANIFEST.exists():
        if deploy_requested:
            raise ValueError('create and verify the physical Arch APFSX volume first')
        return dict(action='plan only', archive=str(archive),
                    archive_sha256=artifact['archive_sha256'],
                    archive_verified=True, required_files=len(artifact['required_files']),
                    package_count=artifact['package_count'],
                    arch_volume_created=False)
    vol = json.loads(volume.MANIFEST.read_text())
    volume.verify(vol)
    if RECORD.exists() or RECORD.is_symlink():
        if deploy_requested:
            raise ValueError('physical Arch root already has a deployment record')
        return verify_deployment(vol, artifact)
    if deploy_requested:
        return deploy(vol, archive, artifact)
    return dict(action='plan only', archive=str(archive),
                archive_sha256=artifact['archive_sha256'], archive_verified=True,
                volume_uuid=vol['volume_uuid'], volume_verified=True,
                root_deployed=False, boot_handoff_path=BOOT_HANDOFF)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--deploy', action='store_true',
                        help='explicitly extract the verified pinned root onto the recorded APFSX volume')
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.deploy), indent=2))
    except (KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Physical Arch root check failed: {error}\n')


if __name__ == '__main__':
    main()
