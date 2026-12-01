#!/usr/bin/env python3
"""Create a stopping framebuffer checkpoint from a staged T6020 collection."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import uuid

from make_collection_checkpoint import sections
from make_entry_checkpoint import verify_boot_video_layout
from stock_collection import fileset_entries, load_commands

HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    manifest = json.loads((args.bundle / 'manifest.json').read_text())
    collection = args.bundle / 'kernel.development.t6020.kc'
    if collection.resolve() == args.output.resolve() or args.output.exists():
        raise ValueError('output must be a new file')
    source = collection.read_bytes()
    digest = hashlib.sha256(source).hexdigest()
    if manifest['configuration'] != 'DEVELOPMENT_ARM64_T6020' or digest != manifest['collection_sha256']:
        raise ValueError('expected an intact staged T6020 collection')
    entries = fileset_entries(source)
    kernel, = [entry for entry in entries if entry['identifier'] == 'com.apple.kernel']
    if kernel['uuid'] != manifest['kernel_uuid']:
        raise ValueError('embedded kernel UUID differs from the manifest')
    outer_commands = list(load_commands(source))
    thread, = [offset for command, offset, size in outer_commands if command == 5 and size == 288]
    if struct.unpack_from('<II', source, thread + 8) != (6, 68):
        raise ValueError('unexpected AArch64 thread state')
    entry = struct.unpack_from('<Q', source, thread + 272)[0]
    kernel_header, = [struct.unpack_from('<Q', source, offset + 16)[0]
                      for command, offset, size in outer_commands if command == 0x80000035
                      and b'com.apple.kernel\0' in source[offset:offset + size]]
    boot_section, = [item for item in sections(source, kernel_header)
                     if item[:2] == ('__TEXT_BOOT_EXEC', '__bootcode') and item[5]]
    _, _, address, code_size, position, _, _ = boot_section
    tail = (code_size + 3) & ~3
    segment, = [offset for command, offset, _ in outer_commands if command == 0x19
                and source[offset + 8:offset + 24].rstrip(b'\0') == b'__TEXT_BOOT_EXEC']
    base, mapped_size, file_start, file_size = struct.unpack_from('<4Q', source, segment + 24)
    if (entry != address or base != address or file_start != position
            or file_size > mapped_size or position + file_size > len(source)
            or not struct.unpack_from('<I', source, segment + 60)[0] & 4
            or source[position:position + 4] != bytes.fromhex('5f2403d5')):
        raise ValueError('unexpected entry or executable segment layout')

    args.output.parent.mkdir(parents=True, exist_ok=True)
    verify_boot_video_layout()
    obj = args.output.with_suffix('.checkpoint.o')
    subprocess.run(['xcrun', 'clang', '-arch', 'arm64e', '-c',
                    str(HERE / 'entry_checkpoint.S'), '-o', str(obj)], check=True)
    code = obj.read_bytes()
    text, = [item for item in sections(code) if item[1] == '__text']
    _, _, _, size, offset, _, section_header = text
    if struct.unpack_from('<I', code, section_header + 60)[0] or not 0 < size <= 256 or size % 4:
        raise ValueError('expected relocation-free AArch64 checkpoint code')
    destination = position + tail
    if tail + size > file_size or any(source[destination:destination + size]):
        raise ValueError('checkpoint needs an unused, file-backed executable tail')
    if any(start < address + tail + size and start + length > address + tail
           for _, _, start, length, _, _, _ in sections(source, kernel_header)):
        raise ValueError('checkpoint tail intersects an existing kernel section')
    displacement = tail - 4
    if not 0 < displacement < (1 << 27):
        raise ValueError('checkpoint is out of AArch64 branch range')

    output = bytearray(source)
    struct.pack_into('<I', output, position + 4, 0x14000000 | (displacement >> 2))
    output[destination:destination + size] = code[offset:offset + size]
    # Keep the original embedded UUIDs used by collection fixup metadata.
    outer_uuid, = [offset for command, offset, size in outer_commands if command == 0x1b and size == 24]
    diagnostic_uuid = uuid.uuid5(uuid.NAMESPACE_OID, hashlib.sha256(output).hexdigest())
    output[outer_uuid + 8:outer_uuid + 24] = diagnostic_uuid.bytes
    if fileset_entries(bytes(output)) != entries:
        raise ValueError('embedded collection identities changed')
    with args.output.open('xb') as stream:
        stream.write(output)
    report = {'input_sha256': digest, 'diagnostic_sha256': hashlib.sha256(output).hexdigest(),
              'diagnostic_collection_uuid': str(diagnostic_uuid).upper(),
              'embedded_kernel_uuid': kernel['uuid'], 'entry': hex(entry),
              'checkpoint': hex(address + tail), 'entry_file_offset': position,
              'checkpoint_file_offset': destination, 'checkpoint_bytes': size,
              'expected_result': 'red tile in the top-left corner, then intentional halt',
              'installed': False, 'booted': False}
    args.output.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
