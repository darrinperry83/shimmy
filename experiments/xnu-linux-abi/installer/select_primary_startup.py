#!/usr/bin/env python3
"""Inspect or explicitly restore Macintosh HD as the normal startup disk.

The default action is read-only. --select checks the recorded primary APFS
System/Data group and asks the Mac owner before changing the startup selection.
It does not reboot, install a kernel, or change boot policy.
"""

import argparse
import getpass
import os
import pwd
import re
import subprocess
import sys

import physical_volume as volume


PRIMARY_SYSTEM = 'CD1316BC-8F20-49CB-A82B-5415FABA1D84'
DEVICE = re.compile(r'/dev/disk[0-9]+s[0-9]+\Z')


def inspect():
    current = volume.container()  # Confirms this Mac, build, and booted primary group.
    groups = volume.diskutil('apfs', 'listVolumeGroups', '-plist')['Containers']
    matches = [group for container in groups
               if container.get('APFSContainerUUID') == volume.CONTAINER_UUID
               for group in container.get('VolumeGroups', [])
               if group.get('APFSVolumeGroupUUID') == volume.PRIMARY_GROUP]
    if len(matches) != 1:
        raise ValueError('recorded Macintosh HD volume group is missing or ambiguous')
    members = matches[0].get('Volumes', [])
    if (len(members) != 2 or
            {(item.get('Role'), item.get('DiskUUID')) for item in members} != {
                ('System', PRIMARY_SYSTEM), ('Data', volume.PRIMARY_GROUP)}):
        raise ValueError('recorded Macintosh HD System/Data group changed')
    system = next(item for item in members if item['Role'] == 'System')
    identifier = system.get('DeviceIdentifier', '')
    target = '/dev/' + identifier
    if not DEVICE.fullmatch(target):
        raise ValueError('Macintosh HD System device identifier is invalid')
    info = volume.diskutil('info', '-plist', PRIMARY_SYSTEM)
    if (info.get('VolumeUUID') != PRIMARY_SYSTEM or
            info.get('APFSVolumeGroupID') != volume.PRIMARY_GROUP or
            info.get('APFSContainerReference') != current['ContainerReference'] or
            info.get('DeviceIdentifier') != identifier or
            info.get('FilesystemName') != 'APFS'):
        raise ValueError('Macintosh HD System volume does not match its recorded identity')
    booted = volume.diskutil('info', '-plist', '/')
    booted_device = booted.get('DeviceIdentifier', '')
    booted_system = (booted_device == identifier and
                     booted.get('VolumeUUID') == PRIMARY_SYSTEM)
    booted_snapshot = (booted.get('APFSSnapshot') is True and
                       re.fullmatch(re.escape(identifier) + r's[0-9]+', booted_device))
    if (booted.get('APFSVolumeGroupID') != volume.PRIMARY_GROUP or
            booted.get('APFSContainerReference') != current['ContainerReference'] or
            booted.get('MountPoint') != '/' or
            not (booted_system or booted_snapshot)):
        raise ValueError('the running macOS is not the recorded Macintosh HD System')
    selected = subprocess.check_output(['/usr/sbin/bless', '--getBoot'],
                                       text=True).strip()
    if not DEVICE.fullmatch(selected):
        raise ValueError('current selected startup device is unavailable')
    return {'primary_system_uuid': PRIMARY_SYSTEM,
            'primary_group_uuid': volume.PRIMARY_GROUP,
            'primary_device': target,
            'selected_device': selected,
            'primary_selected': selected == target}


def owner():
    name = os.environ.get('SUDO_USER', '')
    if os.geteuid() != 0 or not sys.stdin.isatty() or not name or name == 'root':
        raise PermissionError('run --select from the Mac owner’s interactive Terminal with sudo')
    try:
        account = pwd.getpwnam(name)
        uid = int(os.environ.get('SUDO_UID', ''))
    except (KeyError, ValueError) as error:
        raise PermissionError('sudo owner identity is unavailable') from error
    if uid != account.pw_uid or uid == 0:
        raise PermissionError('sudo owner identity does not match the Mac account')
    return name


def select(plan):
    if plan['primary_selected']:
        return plan
    name = owner()
    print('Macintosh HD will be selected for normal startup.')
    if input('Type MACOS to continue: ') != 'MACOS':
        raise ValueError('selection cancelled')
    password = getpass.getpass(f'Mac volume owner password for {name}: ')
    try:
        result = subprocess.run(
            ['/usr/sbin/bless', '--setBoot', '--device', plan['primary_device'],
             '--user', name, '--stdinpass'],
            input=password.encode(), check=False)
    finally:
        del password
    selected = subprocess.check_output(['/usr/sbin/bless', '--getBoot'],
                                       text=True).strip()
    if result.returncode or selected != plan['primary_device']:
        raise ValueError(f'Macintosh HD selection failed; current startup device: {selected}')
    return dict(plan, selected_device=selected, primary_selected=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--select', action='store_true',
                        help='explicit owner-authenticated startup selection; no reboot')
    args = parser.parse_args()
    try:
        plan = inspect()
        if args.select:
            plan = select(plan)
        print(f"Macintosh HD System: {plan['primary_device']}")
        print(f"Current startup selection: {plan['selected_device']}")
        if plan['primary_selected']:
            print('Macintosh HD is selected for normal startup.')
        else:
            print('Macintosh HD is not selected. Use --select with the Mac owner '
                  'to restore normal startup before the next restart.')
    except (OSError, ValueError, PermissionError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Macintosh HD startup selection refused: {error}\n')


if __name__ == '__main__':
    main()
