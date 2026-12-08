#!/usr/bin/env python3
"""Read back the active test-group stock XNU custom object after Recovery.

This reads LocalPolicy and Preboot only. It never configures or selects boot.
Run as root in macOS after the guarded ``stock`` command has succeeded.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent
sys.path.insert(0, str(PROJECT))
from stock_collection import decode_collection, fileset_entries
from stock_inventory import der_node, im4p_object

sys.path.insert(0, str(PROJECT / 'installer'))
import physical_volume as volume
import select_paired_recovery as recovery

EXPECTED_SHA256 = 'ae3f7e0a11ec1f0f4b70b5a4bb893634783d5ed05bf1ff43e0be64ae7599a244'
EXPECTED_KERNEL_UUID = '24CFFB64-4032-38AF-AD6A-48C74B5137BD'
COIH = re.compile(r'[0-9A-Fa-f]{96}\Z')


def selected_coih():
    if os.geteuid() != 0:
        raise PermissionError('read-only policy check requires administrator access')
    output = subprocess.check_output(
        ['/usr/bin/bputil', '-d', '-v', volume.TEST_GROUP], text=True)
    found = re.findall(
        r'(?im)^\s*CustomKC or fuOS Image4 Hash\s+\(coih\):\s*([0-9A-Fa-f]{96})\s*$',
        output)
    if len(found) != 1:
        raise ValueError('test-group policy has no unambiguous custom-object hash')
    return found[0].upper()


def decode_fuos(path):
    """Decode an IM4P fuos custom KC by changing its type in memory only."""
    im4p = im4p_object(path.read_bytes())
    tag, position, end = der_node(im4p, 0, len(im4p))
    if tag != 0x30:
        raise ValueError('custom object is not an IM4P sequence')
    first, _start, position = der_node(im4p, position, end)
    if first != 0x16:
        raise ValueError('custom object has no IM4P identifier')
    second, start, stop = der_node(im4p, position, end)
    if second != 0x16 or im4p[start:stop] != b'fuos':
        raise ValueError('custom object does not contain a fuos KC')
    return decode_collection(im4p[:start] + b'krnl' + im4p[stop:])


def verify_object(path, expected_sha=EXPECTED_SHA256, expected_uuid=EXPECTED_KERNEL_UUID):
    info = path.lstat()
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or
            info.st_gid != 0 or info.st_size <= 0):
        raise ValueError('custom Preboot object is missing or unsafe')
    raw = decode_fuos(path)
    digest = hashlib.sha256(raw).hexdigest()
    entries = fileset_entries(raw)
    kernels = [item['uuid'] for item in entries if item['identifier'] == 'com.apple.kernel']
    if digest != expected_sha or len(entries) != 357 or kernels != [expected_uuid]:
        raise ValueError('custom Preboot object does not embed the expected stock KC')
    return {'object': str(path), 'object_size': info.st_size,
            'decoded_collection_sha256': digest,
            'embedded_kernel_uuid': kernels[0], 'fileset_entries': len(entries),
            'verified': True}


def main():
    try:
        identity = recovery.inspect()
        if identity['target_group_uuid'] != volume.TEST_GROUP:
            raise ValueError('wrong test volume group')
        active = Path(identity['active_preboot_entry'])
        name = active.read_text().strip()
        if not COIH.fullmatch(name):
            raise ValueError('active Preboot entry changed or is invalid')
        coih = selected_coih()
        path = (active.parent / name / 'System/Library/Caches/com.apple.kernelcaches' /
                ('kernelcache.custom.' + coih))
        result = verify_object(path)
        print(json.dumps({'schema': 1, 'test_group_uuid': volume.TEST_GROUP,
                          'policy_coih': coih, 'active_preboot_entry': name,
                          **result, 'physical_boot_proven': False}, indent=2))
    except (OSError, ValueError, KeyError, PermissionError,
            subprocess.CalledProcessError) as error:
        raise SystemExit(f'Stock XNU object verification refused: {error}')


if __name__ == '__main__':
    main()
