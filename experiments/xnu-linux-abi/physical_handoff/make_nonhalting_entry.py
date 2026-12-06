#!/usr/bin/env python3
"""Make a non-halting, visible T6020 entry variant from a pinned collection.

This only writes a new local collection. It does not install a boot object,
change policy, or claim a physical boot result.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import uuid

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from make_collection_checkpoint import sections  # noqa: E402
from make_entry_checkpoint import verify_boot_video_layout  # noqa: E402
from stock_collection import fileset_entries, load_commands  # noqa: E402


def branch_word(source, target):
    displacement = target - source
    if displacement % 4:
        raise ValueError('unaligned AArch64 branch')
    words = displacement // 4
    if not -(1 << 25) <= words < (1 << 25):
        raise ValueError('AArch64 branch is out of range')
    return 0x14000000 | (words & ((1 << 26) - 1))


def build(bundle, output, *, allow_unverified_early_framebuffer=False):
    if not allow_unverified_early_framebuffer:
        raise ValueError('early framebuffer mapping is unverified; pass '
                         '--allow-unverified-early-framebuffer for an offline diagnostic only')
    bundle = bundle.resolve()
    output = output.resolve()
    collection = bundle / 'kernel.development.t6020.kc'
    if output == collection or output.exists() or output.with_suffix('.json').exists():
        raise ValueError('output and report must be new paths')
    manifest = json.loads((bundle / 'manifest.json').read_text())
    if (manifest.get('configuration') != 'DEVELOPMENT_ARM64_T6020' or
            manifest.get('model') != 'Mac14,5' or manifest.get('board') != 'j414cap' or
            manifest.get('build') != '25F80'):
        raise ValueError('expected the pinned physical Mac14,5 collection')
    source = collection.read_bytes()
    digest = hashlib.sha256(source).hexdigest()
    if digest != manifest['collection_sha256']:
        raise ValueError('staged collection digest mismatch')
    entries = fileset_entries(source)
    if len(entries) != manifest['stock_collection_entry_count']:
        raise ValueError('collection entry set differs from the staged receipt')
    kernel, = (item for item in entries if item['identifier'] == 'com.apple.kernel')
    if kernel['uuid'] != manifest['kernel_uuid']:
        raise ValueError('embedded kernel UUID differs from the staged receipt')

    commands = list(load_commands(source))
    thread, = (offset for command, offset, size in commands if command == 5 and size == 288)
    if struct.unpack_from('<II', source, thread + 8) != (6, 68):
        raise ValueError('unexpected ARM64 thread state')
    entry = struct.unpack_from('<Q', source, thread + 272)[0]
    kernel_header, = (struct.unpack_from('<Q', source, offset + 16)[0]
                      for command, offset, size in commands if command == 0x80000035 and
                      b'com.apple.kernel\0' in source[offset:offset + size])
    section, = (item for item in sections(source, kernel_header)
                if item[:2] == ('__TEXT_BOOT_EXEC', '__bootcode') and item[5])
    _, _, address, code_size, position, _, _ = section
    segment, = (offset for command, offset, _ in commands if command == 0x19 and
                source[offset + 8:offset + 24].rstrip(b'\0') == b'__TEXT_BOOT_EXEC')
    base, mapped_size, file_start, file_size = struct.unpack_from('<4Q', source, segment + 24)
    if (entry != address or base != address or file_start != position or
            file_size > mapped_size or position + file_size > len(source) or
            not struct.unpack_from('<I', source, segment + 60)[0] & 4):
        raise ValueError('unexpected executable entry section layout')
    # This is the KDK T6020 locore contract, not the source-tree _start stub.
    # The x1->x26 transfer is evidence that the initial path carries BootArgs
    # in x1. Refuse a different locore instead of guessing at register state.
    expected = {0: 0xd503245f, 4: 0xd2800088, 8: 0xeb08001f,
                12: 0x540000c1, 0x6c: 0xaa0103fa, 0x70: 0xaa0203fb}
    if any(struct.unpack_from('<I', source, position + offset)[0] != value
           for offset, value in expected.items()):
        raise ValueError('T6020 locore entry differs from the verified handoff')

    verify_boot_video_layout()
    with tempfile.TemporaryDirectory(prefix='rdxnu-handoff-') as temp:
        obj = Path(temp) / 'nonhalting_entry.o'
        subprocess.run(['xcrun', 'clang', '-arch', 'arm64e', '-c',
                        str(HERE / 'nonhalting_entry.S'), '-o', str(obj)], check=True)
        object_data = obj.read_bytes()
    text, = (item for item in sections(object_data) if item[1] == '__text')
    _, _, _, size, object_offset, _, section_header = text
    if (struct.unpack_from('<I', object_data, section_header + 60)[0] or
            not 0 < size <= 256 or size % 4):
        raise ValueError('handoff code must be short, aligned and relocation free')
    payload = bytearray(object_data[object_offset:object_offset + size])
    if struct.unpack_from('<I', payload, size - 8)[0] != 0xd2800088 or \
            struct.unpack_from('<I', payload, size - 4)[0] != 0x14000000:
        raise ValueError('handoff must replay the displaced instruction before return')
    tail = (code_size + 3) & ~3
    destination = position + tail
    if (tail + size > file_size or any(source[destination:destination + size]) or
            any(start < address + tail + size and start + length > address + tail
                for _, _, start, length, _, _, _ in sections(source, kernel_header))):
        raise ValueError('no unused, file-backed executable tail for the handoff')
    branch_to_probe = branch_word(entry + 4, address + tail)
    branch_to_entry = branch_word(address + tail + size - 4, entry + 8)
    struct.pack_into('<I', payload, size - 4, branch_to_entry)
    result = bytearray(source)
    struct.pack_into('<I', result, position + 4, branch_to_probe)
    result[destination:destination + size] = payload
    outer_uuid, = (offset for command, offset, length in commands
                   if command == 0x1b and length == 24)
    new_uuid = uuid.uuid5(uuid.NAMESPACE_OID, hashlib.sha256(result).hexdigest())
    result[outer_uuid + 8:outer_uuid + 24] = new_uuid.bytes
    if fileset_entries(bytes(result)) != entries:
        raise ValueError('embedded kernel or driver identities changed')
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        stream.write(result)
    report = dict(input_collection=str(collection), input_sha256=digest,
                  output_collection=str(output), output_sha256=hashlib.sha256(result).hexdigest(),
                  collection_uuid=str(new_uuid).upper(), embedded_kernel_uuid=kernel['uuid'],
                  entry=hex(entry), bootargs_register='x1', entry_file_offset=position,
                  handoff=hex(address + tail), handoff_file_offset=destination,
                  handoff_bytes=size, branch_to_probe=hex(branch_to_probe),
                  branch_to_entry=hex(branch_to_entry), displaced_instruction='mov x8, #4',
                  original_entry_resumes_at=hex(entry + 8), nonhalting=True,
                  expected_visible_marker='white tile at (32,32), then original kernel startup',
                  early_framebuffer_mapping_verified=False,
                  safe_for_physical_boot=False,
                  physical_boot_observed=False, installed=False)
    output.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--allow-unverified-early-framebuffer', action='store_true',
                        help='acknowledge unverified framebuffer mapping at kernel entry; offline experiment only')
    args = parser.parse_args()
    print(json.dumps(build(args.bundle, args.output,
                           allow_unverified_early_framebuffer=args.allow_unverified_early_framebuffer), indent=2))


if __name__ == '__main__':
    main()
