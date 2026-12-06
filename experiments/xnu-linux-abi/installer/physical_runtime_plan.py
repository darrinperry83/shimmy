#!/usr/bin/env python3
"""Read-only 25F80 native runtime inventory for the RDXNU-Test System stub.

This prints a proposed file map. It never stages a file, mounts a volume, or
changes boot policy. Host-file verification does not establish that dyld can
load these files from the small System volume during physical process 1.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys

# Importing the volume identity checks must not create __pycache__ on a plan run.
sys.dont_write_bytecode = True
import physical_volume as volume


ABI = Path(__file__).resolve().parent.parent
STUB = Path('/Volumes/RDXNU-Test')
CRYPTEX_DYLD = Path('/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld')
MOUNT_LINK = Path('/sbin/mount_apfs')
MOUNT_SOURCE = Path('/System/Library/Filesystems/apfs.fs/Contents/Resources/mount_apfs')
BOOTSTRAP = ABI / 'out/physical-bootstrap/rdxnu-init'
BOOTSTRAP_RECEIPT = ABI / 'out/physical-bootstrap/receipt.json'
BOOTSTRAP_SOURCE = ABI / 'physical_bootstrap/rdxnu_init.c'
EXPECTED_LINK = Path('../System/Library/Filesystems/apfs.fs/Contents/Resources/mount_apfs')
DIRECT_INIT = {
    '/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit',
    '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation',
    '/usr/lib/libSystem.B.dylib',
}
EXPECTED_CLOSURE = {
    'transitive_images': 163,
    'images_without_standalone_files': 160,
    'arm64e_cache_files': 13,
    'arm64e_cache_bytes': 5800706048,
    'mount_helper_additional_hard_images': 0,
}

# Recorded from the physical Mac14,5's 25F80 OS assets. An OS update or a
# different cache slice requires a fresh analysis, never a silent re-pin.
PINNED = (
    ('dyld', Path('/usr/lib/dyld'), '/usr/lib/dyld', 2374000,
     '80d8943e882f81d2b9aed35e3689be36878d34a8af5289c564856147d11a368e'),
    ('mount_apfs', MOUNT_SOURCE, '/sbin/mount_apfs', 140048,
     '80b2390ca1586a6d452421f2102fb1074c45b610677afe3e7a94164db1ea2983'),
    ('dyld_shared_cache_arm64e', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e',
     '/System/Library/dyld/dyld_shared_cache_arm64e', 573440,
     '2d5ec323938a842298610eb66a51e2307a2e10a220b26432672c7c4f8e7256a9'),
    ('dyld_shared_cache_arm64e.01', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.01',
     '/System/Library/dyld/dyld_shared_cache_arm64e.01', 1706196992,
     '4c449faa3838baf9e7c41349de7633ca55fc5226f92f4681e118a50f1aa24099'),
    ('dyld_shared_cache_arm64e.02.dylddata', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.02.dylddata',
     '/System/Library/dyld/dyld_shared_cache_arm64e.02.dylddata', 234373120,
     '0a1ee5440ac436841350e3712f5e51f5c8a2bccefbe08d8ea794789857ac1931'),
    ('dyld_shared_cache_arm64e.03.dyldreadonly', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.03.dyldreadonly',
     '/System/Library/dyld/dyld_shared_cache_arm64e.03.dyldreadonly', 126894080,
     '456b51ab7e09ff5fd4304d61208e1729d2755b0039cc12c77b512fcd87c02bc8'),
    ('dyld_shared_cache_arm64e.04.dyldlinkedit', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.04.dyldlinkedit',
     '/System/Library/dyld/dyld_shared_cache_arm64e.04.dyldlinkedit', 601980928,
     '26a0006d06152ebdb28c9a3acadf3ef581b76701a9db8ad6d6f211186355b813'),
    ('dyld_shared_cache_arm64e.05', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.05',
     '/System/Library/dyld/dyld_shared_cache_arm64e.05', 1824473088,
     'c577eb2d455c1b28ff93309a1997ac29c26b92773b734cce721055b7605a3782'),
    ('dyld_shared_cache_arm64e.06.dylddata', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.06.dylddata',
     '/System/Library/dyld/dyld_shared_cache_arm64e.06.dylddata', 237486080,
     'ec49b8403d194630724d3b735b1acdc91977b0df9728edf75b28be380ba011f7'),
    ('dyld_shared_cache_arm64e.07.dyldreadonly', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.07.dyldreadonly',
     '/System/Library/dyld/dyld_shared_cache_arm64e.07.dyldreadonly', 7290880,
     'e08ebec9d03ea2a3b719637a934947fce46fb9466d4a993bae2691cfd6548ba3'),
    ('dyld_shared_cache_arm64e.08.dyldlinkedit', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.08.dyldlinkedit',
     '/System/Library/dyld/dyld_shared_cache_arm64e.08.dyldlinkedit', 613711872,
     '515160f549cbcd168f9ab3cd14b5bcb928ee851f90c11ca213bf3dbd8703cb70'),
    ('dyld_shared_cache_arm64e.09', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.09',
     '/System/Library/dyld/dyld_shared_cache_arm64e.09', 172654592,
     '73e88e4fabf068b0238744a447beb301ceb17ed63c9ffef53aeadd5c1939c56f'),
    ('dyld_shared_cache_arm64e.10.dylddata', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.10.dylddata',
     '/System/Library/dyld/dyld_shared_cache_arm64e.10.dylddata', 22331392,
     '5690188b1dfd1b0d506b56e59d286d416934fdf237d3fb423168c6d050224c80'),
    ('dyld_shared_cache_arm64e.11', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.11',
     '/System/Library/dyld/dyld_shared_cache_arm64e.11', 32768,
     '355e539ef8c657be2c538b6308d5d57a8243c36249cf1c3870327725dfdf63d6'),
    ('dyld_shared_cache_arm64e.12.dyldlinkedit', CRYPTEX_DYLD / 'dyld_shared_cache_arm64e.12.dyldlinkedit',
     '/System/Library/dyld/dyld_shared_cache_arm64e.12.dyldlinkedit', 252706816,
     '5c9c8a4c47b06f7a21cf853241618e08cebacc63e36fd5a70b451af7b648f89d'),
)


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def regular_file(path):
    if not stat.S_ISREG(path.lstat().st_mode):
        raise ValueError(f'expected a standalone regular file: {path}')


def verify_pinned_file(path, size, sha256):
    regular_file(path)
    if path.stat().st_size != size or digest(path) != sha256:
        raise ValueError(f'25F80 asset changed: {path}')


def validate_asset_inventory():
    if not MOUNT_LINK.is_symlink() or MOUNT_LINK.readlink() != EXPECTED_LINK:
        raise ValueError('host /sbin/mount_apfs link changed')
    if MOUNT_LINK.resolve(strict=True) != MOUNT_SOURCE:
        raise ValueError('host mount_apfs resolved to a different file')
    cache = {item.name for item in CRYPTEX_DYLD.glob('dyld_shared_cache_arm64e*')
             if item.suffix not in {'.map', '.atlas'}}
    expected = {name for name, _, _, _, _ in PINNED[2:]}
    if cache != expected:
        raise ValueError('host arm64e cache/subcache set changed')
    if sum(size for _, _, _, size, _ in PINNED[2:]) != EXPECTED_CLOSURE['arm64e_cache_bytes']:
        raise ValueError('pinned cache byte total is inconsistent')
    for _, path, _, size, sha256 in PINNED:
        verify_pinned_file(path, size, sha256)


def command(*args):
    return subprocess.check_output(args, text=True).strip()


def verify_bootstrap():
    regular_file(BOOTSTRAP_RECEIPT)
    receipt_bytes = BOOTSTRAP_RECEIPT.read_bytes()
    receipt = json.loads(receipt_bytes)
    if (receipt.get('schema') != 1 or
            receipt.get('artifact') != 'out/physical-bootstrap/rdxnu-init' or
            receipt.get('destination') != '/sbin/rdxnu-init' or
            receipt.get('architecture') != 'arm64' or
            receipt.get('dylinker') != '/usr/lib/dyld' or
            receipt.get('mount_helper') != '/sbin/mount_apfs' or
            receipt.get('runtime_closure_verified') is not False or
            receipt.get('bootable') is not False or
            set(receipt.get('direct_dylibs', [])) != DIRECT_INIT or
            any(receipt.get('observed_host_runtime_closure', {}).get(k) != v
                for k, v in EXPECTED_CLOSURE.items())):
        raise ValueError('native bootstrap receipt does not match the unbooted 25F80 candidate')
    for key in ('sha256', 'source_sha256'):
        if not re.fullmatch(r'[0-9a-f]{64}', receipt.get(key, '')):
            raise ValueError(f'native bootstrap receipt has invalid {key}')
    regular_file(BOOTSTRAP)
    regular_file(BOOTSTRAP_SOURCE)
    if digest(BOOTSTRAP) != receipt['sha256'] or digest(BOOTSTRAP_SOURCE) != receipt['source_sha256']:
        raise ValueError('native bootstrap binary/source changed since receipt generation')
    subprocess.run(['/usr/bin/codesign', '--verify', '--strict', str(BOOTSTRAP)], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if 'Mach-O 64-bit executable arm64' not in command('/usr/bin/file', str(BOOTSTRAP)):
        raise ValueError('native bootstrap is not an arm64 Mach-O executable')
    libraries = command('/usr/bin/otool', '-L', str(BOOTSTRAP)).splitlines()
    direct = {line.strip().split(' (', 1)[0] for line in libraries[1:] if line.strip()}
    if direct != DIRECT_INIT or 'name /usr/lib/dyld ' not in command('/usr/bin/otool', '-l', str(BOOTSTRAP)):
        raise ValueError('native bootstrap load commands changed')
    return {
        'name': 'rdxnu-init', 'source': str(BOOTSTRAP),
        'destination': '/sbin/rdxnu-init',
        'size': BOOTSTRAP.stat().st_size, 'sha256': receipt['sha256'],
        'receipt_source': str(BOOTSTRAP_RECEIPT),
        'receipt_size': len(receipt_bytes),
        'receipt_sha256': hashlib.sha256(receipt_bytes).hexdigest(),
        'receipt_candidate_destination': '/rdxnu/physical-bootstrap-receipt.json',
    }


def destination_status(destination, size, sha256):
    """Inspect only within the known mounted stub; never follow a target symlink."""
    relative = Path(destination.lstrip('/'))
    if not destination.startswith('/') or '..' in relative.parts:
        raise ValueError(f'unsafe proposed destination: {destination}')
    path = STUB / relative
    current = STUB
    for component in relative.parts[:-1]:
        current /= component
        if current.is_symlink():
            return 'unsafe-parent-symlink'
        if current.exists() and not current.is_dir():
            return 'parent-is-not-directory'
    if path.is_symlink():
        return 'unsafe-destination-symlink'
    if not path.exists():
        return 'missing'
    if not path.is_file():
        return 'destination-is-not-file'
    return 'verified' if path.stat().st_size == size and digest(path) == sha256 else 'content-conflict'


def inspect():
    if STUB.is_symlink() or not STUB.is_dir():
        raise ValueError('RDXNU-Test System mountpoint is missing or a symlink')
    current = volume.container()  # Read-only exact machine, container and volume checks.
    volume.expected_volume(STUB, volume.TEST_SYSTEM, volume.TEST_GROUP)
    validate_asset_inventory()
    bootstrap = verify_bootstrap()
    assets = [bootstrap] + [
        {'name': name, 'source': str(source), 'destination': destination,
         'size': size, 'sha256': sha256}
        for name, source, destination, size, sha256 in PINNED
    ]
    for asset in assets:
        asset['target_path'] = str(STUB / asset['destination'].lstrip('/'))
        asset['target_status'] = destination_status(asset['destination'], asset['size'], asset['sha256'])
    bootstrap['receipt_candidate_target_path'] = str(
        STUB / bootstrap['receipt_candidate_destination'].lstrip('/'))
    bootstrap['receipt_target_status'] = destination_status(
        bootstrap['receipt_candidate_destination'], bootstrap['receipt_size'],
        bootstrap['receipt_sha256'])
    missing = [a['destination'] for a in assets if a['target_status'] == 'missing']
    conflicts = [a['destination'] for a in assets if a['target_status'] not in {'missing', 'verified'}]
    return {
        'schema': 1, 'action': 'read-only runtime staging plan',
        'model': volume.MODEL, 'build': volume.BUILD,
        'target_system_volume': str(STUB), 'target_system_uuid': volume.TEST_SYSTEM,
        'target_group_uuid': volume.TEST_GROUP,
        'container_uuid': current['APFSContainerUUID'],
        'candidate_cache_location': '/System/Library/dyld',
        'candidate_cache_lookup_boot_proven': False,
        'host_assets_pinned_and_verified': True,
        'host_cache_bytes': EXPECTED_CLOSURE['arm64e_cache_bytes'],
        'observed_host_runtime_closure': EXPECTED_CLOSURE,
        'assets': assets, 'missing_destinations': missing,
        'conflicting_destinations': conflicts,
        'boot_handoff_destination': '/rdxnu/physical-root-handoff.conf',
        'runtime_closure_verified_on_stub': False,
        'bootable': False,
        'blocking_gates': [
            'candidate cache lookup at /System/Library/dyld is unproven during physical boot',
            '160 required dylib/framework images are not standalone files on this host',
            'native dyld, cache, mount_apfs, and process-1 execution are untested on this stub',
            'dedicated APFSX Arch root and deployment handoff are outside this runtime verification',
        ],
    }


def main():
    try:
        print(json.dumps(inspect(), indent=2))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
        raise SystemExit(f'Physical native runtime plan failed: {error}') from error


if __name__ == '__main__':
    main()
