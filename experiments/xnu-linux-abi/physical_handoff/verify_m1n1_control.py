#!/usr/bin/env python3
"""Build or verify the pinned, payload-free m1n1 handoff control offline.

This tool only reads or builds an ignored local output directory. It never
mounts a volume, configures boot policy, or selects a startup disk.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys


ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / 'out/m1n1-upstream-reference'
COMMIT = '5d915bad073d11bac9b349a1796155b35ddaf4a5'
RAW = SOURCE / 'build/m1n1.bin'
ELF = SOURCE / 'build/m1n1-raw.elf'
SIZE = 5_046_272
SHA256 = 'b1d9a434da1ef5b3dddeac4e926d9dcf3d471d5236398fff33aa421b87c7c822'
ENTRY = 2048


def digest(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def _output(*args):
    return subprocess.check_output(args, text=True).strip()


def _raw_from_elf(path):
    """Independently derive the flat image from the ELF PT_LOAD segments."""
    data = path.read_bytes()
    if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('raw link output is not little-endian ELF64')
    machine = struct.unpack_from('<H', data, 18)[0]
    entry = struct.unpack_from('<Q', data, 24)[0]
    table = struct.unpack_from('<Q', data, 32)[0]
    ph_size, ph_count = struct.unpack_from('<HH', data, 54)
    if machine != 183 or entry != ENTRY or ph_size != 56 or ph_count < 1:
        raise ValueError('m1n1 ELF machine, entry, or program headers changed')
    segments = []
    for index in range(ph_count):
        offset = table + index * ph_size
        if offset + ph_size > len(data):
            raise ValueError('truncated ELF program headers')
        kind, flags, file_offset, vaddr, _paddr, file_size, _mem_size, _align = \
            struct.unpack_from('<IIQQQQQQ', data, offset)
        if kind == 1 and file_size:
            if file_offset + file_size > len(data) or vaddr + file_size > 16 * 1024 * 1024:
                raise ValueError('invalid m1n1 load segment')
            segments.append((vaddr, data[file_offset:file_offset + file_size], flags))
    if len(segments) != 3 or segments[0][0] != 0:
        raise ValueError('unexpected m1n1 raw load layout')
    image = bytearray(max(start + len(contents) for start, contents, _ in segments))
    occupied = []
    for start, contents, _flags in segments:
        end = start + len(contents)
        if any(start < other_end and other_start < end for other_start, other_end in occupied):
            raise ValueError('overlapping m1n1 load segments')
        image[start:end] = contents
        occupied.append((start, end))
    return bytes(image)


def verify():
    # The host stager runs as root while this pinned source checkout is owned
    # by the Mac user. Restrict Git's ownership exception to this one exact
    # checkout for these read-only queries; do not change global Git config.
    git = ('/usr/bin/git', '-c', 'safe.directory=' + str(SOURCE), '-C', str(SOURCE))
    if _output(*git, 'rev-parse', 'HEAD') != COMMIT:
        raise ValueError('m1n1 upstream source commit changed')
    if _output(*git, 'status', '--porcelain'):
        raise ValueError('m1n1 upstream tracked source is dirty')
    config = (SOURCE / 'config.h').read_text()
    if ('#define USE_FB\n' not in config or
            '\n#define FB_SILENT_MODE\n' in config or
            '\n#define BRINGUP\n' in config or
            '#define USE_DEBUG_USB 0' not in config):
        raise ValueError('m1n1 framebuffer or debug configuration changed')
    if (SOURCE / 'build/build_cfg.h').read_text().strip():
        raise ValueError('m1n1 build enables RELEASE or CHAINLOADING')
    if (SOURCE / 'build/build_tag.h').read_text().strip() != '#define BUILD_TAG "5d915ba"':
        raise ValueError('m1n1 build tag does not identify the pinned source')
    if RAW.is_symlink() or not RAW.is_file() or ELF.is_symlink() or not ELF.is_file():
        raise ValueError('m1n1 raw outputs are absent or unsafe')
    if RAW.stat().st_size != SIZE or digest(RAW) != SHA256:
        raise ValueError('m1n1 raw binary differs from the verified control')
    raw = RAW.read_bytes()
    if raw != _raw_from_elf(ELF):
        raise ValueError('raw image differs from ELF load segments or has appended payload')
    for marker in (b'No valid payload found\n\x00', b'Running proxy...\n\x00'):
        if marker not in raw:
            raise ValueError('expected no-payload proxy path is absent')
    return {
        'schema': 1,
        'state': 'verified-offline-only',
        'source_commit': COMMIT,
        'source': str(SOURCE),
        'raw_binary': str(RAW),
        'raw_size': SIZE,
        'raw_sha256': SHA256,
        'raw_entry_point': ENTRY,
        'release': False,
        'chainloading': False,
        'framebuffer_console': True,
        'appended_payload': False,
        'boot_configured': False,
        'physical_handoff_proven': False,
    }


def build():
    cargo = _output('/opt/homebrew/bin/rustup', 'which', 'cargo', '--toolchain', 'stable')
    toolchain = str(Path(cargo).parent)
    environment = dict(os.environ)
    environment['PATH'] = ':'.join((toolchain, '/opt/homebrew/opt/llvm/bin',
                                  '/opt/homebrew/opt/lld/bin', environment.get('PATH', '')))
    subprocess.run(['/usr/bin/make', '-j8', 'RELEASE=0', 'CHAINLOADING=0',
                    'build/m1n1.bin'], cwd=SOURCE, env=environment, check=True)
    return verify()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', action='store_true',
                        help='compile the pinned raw control in ignored local output, then verify')
    args = parser.parse_args()
    try:
        print(json.dumps(build() if args.build else verify(), indent=2))
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'RDXNU m1n1 control verification failed: {error}\n')


if __name__ == '__main__':
    main()
