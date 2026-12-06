#!/usr/bin/env python3
"""Independently verify a generated non-halting T6020 handoff collection."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from stock_collection import fileset_entries, load_commands  # noqa: E402


def branch_target(address, word):
    if word >> 26 != 0b000101:
        raise ValueError('expected an unconditional AArch64 branch')
    words = word & ((1 << 26) - 1)
    if words & (1 << 25):
        words -= 1 << 26
    return address + words * 4


def verify(report_path):
    report = json.loads(report_path.read_text())
    original = Path(report['input_collection']).read_bytes()
    candidate = Path(report['output_collection']).read_bytes()
    if (len(original) != len(candidate) or
            hashlib.sha256(original).hexdigest() != report['input_sha256'] or
            hashlib.sha256(candidate).hexdigest() != report['output_sha256']):
        raise ValueError('collection bytes differ from the report')
    entry = int(report['entry'], 16)
    handoff = int(report['handoff'], 16)
    position = report['entry_file_offset']
    payload = report['handoff_file_offset']
    length = report['handoff_bytes']
    if (length <= 8 or length % 4 or report['original_entry_resumes_at'] != hex(entry + 8) or
            report['bootargs_register'] != 'x1' or not report['nonhalting'] or
            report.get('early_framebuffer_mapping_verified', False) or
            report.get('safe_for_physical_boot', False)):
        raise ValueError('invalid handoff report')
    if (struct.unpack_from('<I', original, position + 4)[0] != 0xd2800088 or
            struct.unpack_from('<I', candidate, payload + length - 8)[0] != 0xd2800088):
        raise ValueError('displaced locore instruction was not replayed')
    if (branch_target(entry + 4, struct.unpack_from('<I', candidate, position + 4)[0]) != handoff or
            branch_target(handoff + length - 4,
                          struct.unpack_from('<I', candidate, payload + length - 4)[0]) != entry + 8):
        raise ValueError('handoff does not return to original entry+8')
    outer, = (offset for command, offset, size in load_commands(original)
              if command == 0x1b and size == 24)
    changed = {i for i, (a, b) in enumerate(zip(original, candidate)) if a != b}
    allowed = (set(range(position + 4, position + 8)) |
               set(range(payload, payload + length)) |
               set(range(outer + 8, outer + 24)))
    if not changed or not changed <= allowed:
        raise ValueError('collection changed outside the allowed entry, payload and UUID ranges')
    if fileset_entries(original) != fileset_entries(candidate):
        raise ValueError('embedded kernel or driver identity changed')
    return {'verified': True, 'output_sha256': report['output_sha256'],
            'embedded_kernel_uuid': report['embedded_kernel_uuid'],
            'collection_uuid': report['collection_uuid'],
            'changed_byte_count': len(changed), 'handoff_returns_to_entry': True,
            'safe_for_physical_boot': False,
            'physical_boot_observed': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report), indent=2))


if __name__ == '__main__':
    main()
