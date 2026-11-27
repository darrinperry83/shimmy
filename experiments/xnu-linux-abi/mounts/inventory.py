#!/usr/bin/env python3
"""Inventory mount requirements from the pinned installer, without unpacking it."""
import hashlib
import json
from pathlib import Path
import tarfile

ABI = Path(__file__).resolve().parents[1]
DIRECTIVES = {
    'What', 'Where', 'Type', 'Options', 'DirectoryMode',
    'PrivateTmp', 'PrivateDevices', 'PrivateMounts', 'ProtectSystem',
    'ProtectHome', 'ProtectControlGroups', 'ProtectKernelTunables',
    'ProtectKernelModules', 'ProtectKernelLogs', 'ProtectProc', 'ProcSubset',
    'BindPaths', 'BindReadOnlyPaths', 'ReadOnlyPaths', 'ReadWritePaths',
    'InaccessiblePaths', 'TemporaryFileSystem', 'RootDirectory', 'RootImage',
    'MountFlags', 'JoinsNamespaceOf',
}


def inventory(manifest_path):
    manifest = json.loads(manifest_path.read_text())
    archive = ABI / manifest['root_archive']
    with archive.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if digest != manifest['archive_sha256']:
        raise ValueError('installer archive differs from its manifest')
    units = {}
    with tarfile.open(archive, 'r|gz') as tar:
        for member in tar:
            name = member.name.removeprefix('./')
            if not member.isfile() or not (
                name.startswith('usr/lib/systemd/system/') or
                name.startswith('etc/systemd/system/')
            ):
                continue
            content = tar.extractfile(member).read()
            text = content.decode('utf-8', 'strict')
            settings = []
            section = ''
            for line in text.replace('\\\n', '').splitlines():
                line = line.strip()
                if not line or line.startswith(('#', ';')):
                    continue
                if line.startswith('[') and line.endswith(']'):
                    section = line[1:-1]
                    continue
                key, sep, value = line.partition('=')
                if sep and key in DIRECTIVES:
                    settings.append(dict(section=section, key=key, value=value))
            if settings or name.endswith(('.mount', '.automount')):
                units[name] = dict(sha256=hashlib.sha256(content).hexdigest(), settings=settings)
    return dict(
        archive_sha256=digest, unit_count=len(units), units=units,
        scope='Declared mount and filesystem-isolation requirements; not runtime coverage or a native pass',
        native_full_mount_batch_pass=False,
    )


def main():
    latest = json.loads((ABI / 'out/installer/latest.json').read_text())
    result = inventory(ABI / latest['manifest'])
    destination = ABI / 'out/mounts/installer-mount-inventory.json'
    destination.parent.mkdir(exist_ok=True)
    destination.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(dict(path=str(destination), unit_count=result['unit_count'],
                         archive_sha256=result['archive_sha256']), indent=2))


if __name__ == '__main__':
    main()
