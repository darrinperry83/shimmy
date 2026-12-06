#!/usr/bin/env python3
"""Prepare and confirm a fresh APFS target for a disposable VM recovery install."""
import argparse
import json
from pathlib import Path
import tempfile

from start_vm_tty import deploy
from vm_volume import (
    DATA_UUID, MANIFEST, SYSTEM_MANIFEST, SYSTEM_NAME, SYSTEM_TARGET, TARGET,
    check_record, container, ensure_root_idle, info, rpc, trial_slot, trial_volume,
    verify, volume_lock,
)

PROVISION_TARGET = TARGET + '/mnt/arch-trial'
ROOT = Path(__file__).resolve().parent


def save(record, manifest):
    path = manifest.with_suffix('.tmp')
    path.write_text(json.dumps(record, indent=2) + '\n')
    path.replace(manifest)


def prepare(current, recovery, installed, manifest, name, target):
    ensure_root_idle()
    if manifest.exists() or any(v['Name'] == name for v in current['Volumes']):
        raise ValueError('a trial volume already exists')
    free_mib = current['CapacityFree'] // 1024**2
    if free_mib < 1750:
        raise ValueError(f'fresh base install needs 1750 MiB of free VM APFS space; {free_mib} MiB available')

    rpc('/bin/mkdir', target)
    rpc('/usr/sbin/diskutil', 'apfs', 'addVolume', current['ContainerReference'],
        'APFSX', name, '-mountpoint', target)
    fs = info(target)
    volume_uuid = fs['VolumeUUID']
    if (volume_uuid in (recovery['volume_uuid'], installed.get('volume_uuid')) or
            fs['VolumeName'] != name or
            fs['APFSContainerReference'] != current['ContainerReference']):
        raise ValueError('unexpected trial volume identity')
    rpc('/usr/sbin/diskutil', 'enableOwnership', volume_uuid)
    record = dict(name=name, mountpoint=target, volume_uuid=volume_uuid,
                  container_uuid=current['APFSContainerUUID'], data_uuid=DATA_UUID,
                  install_state='awaiting-pacstrap')
    verify(record, container(), name=name, target=target)
    save(record, manifest)
    rpc('/usr/sbin/chown', '0:0', target)
    rpc('/bin/chmod', '755', target)
    with tempfile.TemporaryDirectory(prefix='rdxnu-install-trial-') as directory:
        marker = Path(directory) / 'rdxnu-trial-volume'
        marker.write_text(volume_uuid + '\n')
        deploy(marker, target + '/.rdxnu-install-target')
        suffix = target.removeprefix(PROVISION_TARGET)
        deploy(marker, TARGET + '/root/rdxnu-trial-volume' + suffix)
    deploy(ROOT / 'install_vm_trial.sh', TARGET + '/root/rdxnu-install-trial')
    return record


def finish(current, manifest, name, target):
    record = json.loads(manifest.read_text())
    if record.get('install_state') != 'awaiting-pacstrap':
        raise ValueError('the trial is not waiting for pacstrap')
    verify(record, current, name=name, target=target)
    receipt = rpc('/bin/cat', target + '/.rdxnu-install-complete').decode().strip()
    if receipt != record['volume_uuid']:
        raise ValueError('pacstrap completion receipt does not match the volume')
    for path in ('/usr/lib/systemd/systemd', '/usr/bin/bash', '/usr/bin/pacman'):
        rpc('/bin/test', '-x', target + path)
    packages = rpc('/bin/ls', '-1', target + '/var/lib/pacman/local').decode().splitlines()
    record.update(install_state='configured', install_mountpoint=target,
                  mountpoint=SYSTEM_TARGET,
                  installed_package_count=len([name for name in packages if name != 'ALPM_DB_VERSION']))
    save(record, manifest)
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('prepare', 'finish'))
    parser.add_argument('--trial-slot', type=trial_slot)
    args = parser.parse_args()
    manifest, name = trial_volume(args.trial_slot)
    target = PROVISION_TARGET + (f'-{args.trial_slot}' if args.trial_slot else '')
    with volume_lock():
        current = container()
        recovery = json.loads(MANIFEST.read_text())
        verify(recovery, current)
        if args.command == 'prepare':
            installed = {}
            if SYSTEM_MANIFEST.exists():
                installed = json.loads(SYSTEM_MANIFEST.read_text())
                check_record(installed, current, SYSTEM_NAME, SYSTEM_TARGET)
            record = prepare(current, recovery, installed, manifest, name, target)
        else:
            record = finish(current, manifest, name, target)
    print(json.dumps(record, indent=2))


if __name__ == '__main__':
    main()
