#!/usr/bin/env python3
"""Prepare and confirm a fresh APFS target for a disposable VM recovery install."""
import argparse
import json
from pathlib import Path
import tempfile

from start_vm_tty import deploy
from vm_volume import (
    DATA_UUID, MANIFEST, SYSTEM_MANIFEST, SYSTEM_NAME, SYSTEM_TARGET, TARGET, TRIAL_MANIFEST,
    TRIAL_NAME, container, ensure_root_idle, info, rpc, verify, volume_lock,
)

PROVISION_TARGET = TARGET + '/mnt/arch-trial'
ROOT = Path(__file__).resolve().parent


def save(record):
    path = TRIAL_MANIFEST.with_suffix('.tmp')
    path.write_text(json.dumps(record, indent=2) + '\n')
    path.replace(TRIAL_MANIFEST)


def prepare(current, recovery, installed):
    ensure_root_idle()
    if TRIAL_MANIFEST.exists() or any(v['Name'] == TRIAL_NAME for v in current['Volumes']):
        raise ValueError('a trial volume already exists')
    if current['CapacityFree'] < 1750 * 1024**2:
        raise ValueError('insufficient VM APFS space for a fresh base install')

    rpc('/bin/mkdir', PROVISION_TARGET)
    rpc('/usr/sbin/diskutil', 'apfs', 'addVolume', current['ContainerReference'],
        'APFSX', TRIAL_NAME, '-mountpoint', PROVISION_TARGET)
    fs = info(PROVISION_TARGET)
    volume_uuid = fs['VolumeUUID']
    if (volume_uuid in (recovery['volume_uuid'], installed.get('volume_uuid')) or
            fs['VolumeName'] != TRIAL_NAME or
            fs['APFSContainerReference'] != current['ContainerReference']):
        raise ValueError('unexpected trial volume identity')
    rpc('/usr/sbin/diskutil', 'enableOwnership', volume_uuid)
    record = dict(name=TRIAL_NAME, mountpoint=PROVISION_TARGET, volume_uuid=volume_uuid,
                  container_uuid=current['APFSContainerUUID'], data_uuid=DATA_UUID,
                  install_state='awaiting-pacstrap')
    verify(record, container(), name=TRIAL_NAME, target=PROVISION_TARGET)
    save(record)
    rpc('/usr/sbin/chown', '0:0', PROVISION_TARGET)
    rpc('/bin/chmod', '755', PROVISION_TARGET)
    with tempfile.TemporaryDirectory(prefix='rdxnu-install-trial-') as directory:
        marker = Path(directory) / 'rdxnu-trial-volume'
        marker.write_text(volume_uuid + '\n')
        deploy(marker, PROVISION_TARGET + '/.rdxnu-install-target')
        deploy(marker, TARGET + '/root/rdxnu-trial-volume')
    deploy(ROOT / 'install_vm_trial.sh', TARGET + '/root/rdxnu-install-trial')
    return record


def finish(current):
    record = json.loads(TRIAL_MANIFEST.read_text())
    if record.get('install_state') != 'awaiting-pacstrap':
        raise ValueError('the trial is not waiting for pacstrap')
    verify(record, current, name=TRIAL_NAME, target=PROVISION_TARGET)
    receipt = rpc('/bin/cat', PROVISION_TARGET + '/.rdxnu-install-complete').decode().strip()
    if receipt != record['volume_uuid']:
        raise ValueError('pacstrap completion receipt does not match the volume')
    for path in ('/usr/lib/systemd/systemd', '/usr/bin/bash', '/usr/bin/pacman'):
        rpc('/bin/test', '-x', PROVISION_TARGET + path)
    packages = rpc('/bin/ls', '-1', PROVISION_TARGET + '/var/lib/pacman/local').decode().splitlines()
    record.update(install_state='configured', install_mountpoint=PROVISION_TARGET,
                  mountpoint=SYSTEM_TARGET,
                  installed_package_count=len([name for name in packages if name != 'ALPM_DB_VERSION']))
    save(record)
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('prepare', 'finish'))
    args = parser.parse_args()
    with volume_lock():
        current = container()
        recovery = json.loads(MANIFEST.read_text())
        verify(recovery, current)
        if args.command == 'prepare':
            installed = {}
            if SYSTEM_MANIFEST.exists():
                installed = json.loads(SYSTEM_MANIFEST.read_text())
                verify(installed, current, name=SYSTEM_NAME, target=SYSTEM_TARGET)
            record = prepare(current, recovery, installed)
        else:
            record = finish(current)
    print(json.dumps(record, indent=2))


if __name__ == '__main__':
    main()
