#!/usr/bin/env python3
"""Inspect or explicitly select RDXNU-Test as the next paired Recovery target.

The default action is read-only. --select changes only the Mac's selected
startup volume; it never reboots, changes LocalPolicy, or installs a kernel.
After selection, shut down fully and hold the power button to enter the
Recovery paired to the newly selected startup installation.
"""

import argparse
import getpass
import os
from pathlib import Path
import pwd
import re
import stat
import subprocess
import sys

import physical_volume as volume


DEVICE = re.compile(r'/dev/disk[0-9]+s[0-9]+\Z')
ACTIVE = re.compile(r'[0-9A-Fa-f]{96}\Z')
RECOVERY_SHORTCUT = Path('/Volumes/RDXNU-Test - Data/go')
HANDOFF_SHORTCUT = Path('/Volumes/RDXNU-Test - Data/handoff')


def protected(metadata):
    return metadata.st_uid == 0 and not metadata.st_mode & (stat.S_IWGRP | stat.S_IWOTH)


def preboot_entry(current):
    matches = [item for item in current['Volumes']
               if item.get('Roles') == ['Preboot']]
    if len(matches) != 1:
        raise ValueError('expected exactly one Preboot volume in the target container')
    info = volume.diskutil('info', '-plist', matches[0]['APFSVolumeUUID'])
    mount = info.get('MountPoint')
    if (info.get('VolumeUUID') != matches[0]['APFSVolumeUUID'] or
            info.get('APFSContainerReference') != current['ContainerReference'] or
            not mount):
        raise ValueError('target container Preboot volume is not mounted')
    root = Path(mount)
    if root.is_symlink() or not root.is_dir():
        raise ValueError('Preboot mountpoint is unsafe')
    group = root / volume.TEST_GROUP
    boot = group / 'boot'
    active = boot / 'active'
    if (group.is_symlink() or not group.is_dir() or boot.is_symlink() or
            not boot.is_dir() or active.is_symlink()):
        raise ValueError('RDXNU-Test has no safe active Preboot entry')
    try:
        metadata = active.stat()
        name = active.read_text().strip()
    except OSError as error:
        raise ValueError('RDXNU-Test active Preboot entry is unreadable') from error
    selected = boot / name
    if (not stat.S_ISREG(metadata.st_mode) or not ACTIVE.fullmatch(name) or
            selected.is_symlink() or not selected.is_dir() or
            not all(protected(path.stat()) for path in (group, boot, active, selected))):
        raise ValueError('RDXNU-Test has no verified active Preboot entry')
    return active


def inspect():
    current = volume.container()
    target_info = volume.expected_volume(Path('/Volumes/RDXNU-Test'),
                                         volume.TEST_SYSTEM, volume.TEST_GROUP)
    if target_info.get('APFSContainerReference') != current['ContainerReference']:
        raise ValueError('RDXNU-Test is outside the recorded APFS container')
    identifier = target_info.get('DeviceIdentifier', '')
    target = '/dev/' + identifier
    if not DEVICE.fullmatch(target):
        raise ValueError('RDXNU-Test has an invalid device identifier')
    active = preboot_entry(current)
    selected = subprocess.check_output(['/usr/sbin/bless', '--getBoot'],
                                       text=True).strip()
    if not DEVICE.fullmatch(selected):
        raise ValueError('current selected startup device is unavailable')
    return {'target_system_uuid': volume.TEST_SYSTEM,
            'target_group_uuid': volume.TEST_GROUP,
            'target_device': target,
            'selected_device': selected,
            'test_selected': selected == target,
            'active_preboot_entry': str(active),
            'registered_entry_verified': True}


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
    if plan['test_selected']:
        return plan
    name = owner()
    print('RDXNU-Test will be the temporary startup selection for paired Recovery.')
    print('After this succeeds, shut down fully; do not use a normal Restart.')
    if input('Type RECOVERY to continue: ') != 'RECOVERY':
        raise ValueError('selection cancelled')
    password = getpass.getpass(f'Mac volume owner password for {name}: ')
    try:
        result = subprocess.run(
            ['/usr/sbin/bless', '--setBoot', '--device', plan['target_device'],
             '--user', name, '--stdinpass'],
            input=password.encode(), check=False)
    finally:
        del password
    selected = subprocess.check_output(['/usr/sbin/bless', '--getBoot'],
                                       text=True).strip()
    if result.returncode or selected != plan['target_device']:
        raise ValueError(f'RDXNU-Test selection failed; current startup device: {selected}')
    return dict(plan, selected_device=selected, test_selected=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--select', action='store_true',
                        help='explicit owner-authenticated startup selection; no reboot')
    args = parser.parse_args()
    try:
        plan = inspect()
        if args.select:
            plan = select(plan)
        print(f"RDXNU-Test registered entry: {plan['target_device']}")
        print(f"Current startup selection: {plan['selected_device']}")
        if plan['test_selected']:
            print('RDXNU-Test is selected. Shut down fully. Hold power until Startup Options, '
                  'then choose Options → Continue.')
            if (HANDOFF_SHORTCUT.is_file() and not HANDOFF_SHORTCUT.is_symlink() and
                    protected(HANDOFF_SHORTCUT.stat())):
                print('For the staged handoff control in Recovery Terminal, mount '
                      'RDXNU-Test Data and run: sh /Volumes/RDXNU*Data/handoff')
            elif RECOVERY_SHORTCUT.is_file() and not RECOVERY_SHORTCUT.is_symlink():
                print('In Recovery Terminal, mount RDXNU-Test Data and run: '
                      'sh /Volumes/RDXNU*Data/go')
            else:
                print('The short Recovery command is not staged on RDXNU-Test Data yet. '
                      'Stage and verify it before entering Recovery.')
        else:
            print('RDXNU-Test is not the selected startup installation. '
                  'Run this script with --select from the Mac owner’s Terminal.')
    except (OSError, ValueError, PermissionError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Paired Recovery selection refused: {error}\n')


if __name__ == '__main__':
    main()
