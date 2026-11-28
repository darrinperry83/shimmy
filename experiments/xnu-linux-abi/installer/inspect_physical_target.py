#!/usr/bin/env python3
"""Check the recorded APFS target for a physical XNU experiment, read-only."""
import argparse
import hashlib
import json
import plistlib
import subprocess
from pathlib import Path


def diskutil(*args):
    return plistlib.loads(subprocess.check_output(['/usr/sbin/diskutil', *args]))


def sysctl(name):
    return subprocess.check_output(['/usr/sbin/sysctl', '-n', name], text=True).strip()


def inspect(record_path):
    record = json.loads(record_path.read_bytes())
    manifest_data = record_path.with_name('manifest.json').read_bytes()
    if hashlib.sha256(manifest_data).hexdigest() != record['candidate_manifest_sha256']:
        raise ValueError('kernel bundle manifest changed')
    manifest = json.loads(manifest_data)
    if (manifest['kernel_uuid'] != record['candidate_kernel_uuid'] or
            manifest['build'] != record['required_macos_build']):
        raise ValueError('record does not match the kernel bundle')
    if sysctl('kern.hv_vmm_present') != '0' or sysctl('hw.model') != manifest['model']:
        raise ValueError('machine does not match the physical kernel bundle')

    path = Path(record['installation_target'])
    containers = diskutil('apfs', 'listVolumeGroups', '-plist')['Containers']
    container, = (item for item in containers
                  if item['APFSContainerUUID'] == record['apfs_container_uuid'])
    groups = {group['APFSVolumeGroupUUID']: group['Volumes'] for group in container['VolumeGroups']}
    primary = record['primary_volume_group']
    if {member['Role'] for member in groups.get(primary, [])} != {'System', 'Data'}:
        raise ValueError('primary macOS volume group is missing')

    result = dict(installation_target=str(path), primary_volume_group=primary,
                  candidate_kernel_uuid=manifest['kernel_uuid'], required_build=manifest['build'])
    initial_uuid = record['initial_volume_uuid']
    target_groups = [uuid for uuid, members in groups.items()
                     if any(member['DiskUUID'] == initial_uuid for member in members)]
    if not target_groups:
        volume = diskutil('info', '-plist', str(path))
        volumes = diskutil('apfs', 'list', '-plist')['Containers']
        members, = (item['Volumes'] for item in volumes
                    if item['APFSContainerUUID'] == record['apfs_container_uuid'])
        if (volume.get('MountPoint') != str(path) or volume.get('FilesystemName') != 'APFS' or
                volume.get('APFSVolumeGroupID') or volume['VolumeUUID'] != initial_uuid or
                not any(item['DeviceIdentifier'] == volume['DeviceIdentifier'] and
                        item['APFSVolumeUUID'] == initial_uuid and not item['Roles'] for item in members)):
            raise ValueError('unassigned target does not match the prepared volume')
        return dict(result, device=volume['DeviceIdentifier'], volume_uuid=initial_uuid,
                    state='prepared_volume', installed_build=None)

    group, = target_groups
    if group == primary:
        raise ValueError('target resolves to the primary macOS group')
    members = groups[group]
    if len(members) != 2 or {member['Role'] for member in members} != {'System', 'Data'}:
        raise ValueError('target group does not contain exactly one System and Data volume')
    system, = (member for member in members if member['Role'] == 'System')
    running = diskutil('info', '-plist', '/')
    booted_target = running.get('APFSVolumeGroupID') == group
    mountpoint = Path('/') if booted_target else path
    volume = running if booted_target else diskutil('info', '-plist', str(path))
    # A booted sealed System snapshot has its own disk identifier and UUID.
    system_match = (volume['DeviceIdentifier'] == system['DeviceIdentifier'] and
                    volume['VolumeUUID'] == system['DiskUUID'])
    snapshot_match = (booted_target and volume.get('APFSSnapshot') is True and
                      volume['DeviceIdentifier'].startswith(system['DeviceIdentifier'] + 's'))
    if (volume.get('FilesystemName') != 'APFS' or volume.get('MountPoint') != str(mountpoint) or
            volume.get('APFSVolumeGroupID') != group or not (system_match or snapshot_match)):
        raise ValueError('target mount is not the installed System volume or its booted snapshot')
    system_version = mountpoint / 'System/Library/CoreServices/SystemVersion.plist'
    installed_build = plistlib.loads(system_version.read_bytes())['ProductBuildVersion']
    state = 'matching_system' if installed_build == manifest['build'] else 'different_build'
    return dict(result, device=system['DeviceIdentifier'], volume_uuid=system['DiskUUID'],
                state=state, installed_build=installed_build, target_volume_group=group,
                inspected_mountpoint=str(mountpoint), booted_target=booted_target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target_record', type=Path)
    args = parser.parse_args()
    try:
        result = inspect(args.target_record)
    except (KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Physical target check failed: {error}\n')
    print(json.dumps(result, indent=2))
    return result['state'] == 'different_build'


if __name__ == '__main__':
    raise SystemExit(main())
