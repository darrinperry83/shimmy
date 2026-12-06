#!/usr/bin/env python3
"""Compile only the staged T6020 console marker translation unit offline."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def compile_overlay(stage_report_path, commands_path, output_object):
    stage_report_path = stage_report_path.resolve()
    commands_path = commands_path.resolve()
    output_object = output_object.resolve()
    proof_path = output_object.with_suffix('.compile.json')
    if output_object.exists() or proof_path.exists():
        raise ValueError('object and compile proof must be new paths')
    stage = json.loads(stage_report_path.read_text())
    overlay = Path(stage['overlay_path'])
    source = Path(stage['source_path'])
    if (sha256(overlay.read_bytes()) != stage['overlay_sha256'] or
            sha256(source.read_bytes()) != stage['source_sha256'] or
            not stage['source_overlay_prepared'] or stage['physical_boot_observed']):
        raise ValueError('source overlay or stage report changed')
    commands_data = commands_path.read_bytes()
    commands = json.loads(commands_data)
    matches = [item for item in commands if Path(item.get('file', '')).resolve() == source]
    if len(matches) != 1 or 'DEVELOPMENT_ARM64_T6020' not in str(commands_path):
        raise ValueError('expected one DEVELOPMENT_ARM64_T6020 compile command')
    command = matches[0]
    argv = list(command['arguments'])
    if ('-arch' not in argv or argv[argv.index('-arch') + 1] != 'arm64e' or
            'ARM64_BOARD_CONFIG_T6020' not in argv or argv.count(str(source)) != 1 or
            argv.count('-o') != 1):
        raise ValueError('compile command is not the pinned T6020 arm64e translation unit')
    argv[argv.index(str(source))] = str(overlay)
    argv[argv.index('-o') + 1] = str(output_object)
    output_object.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(argv, cwd=command['directory'], check=True)
    data = output_object.read_bytes()
    if not data:
        raise ValueError('compiler produced an empty object')
    proof = {
        'stage_report': str(stage_report_path),
        'overlay_sha256': stage['overlay_sha256'],
        'compile_commands_sha256': sha256(commands_data),
        'configuration': 'DEVELOPMENT_ARM64_T6020',
        'object_path': str(output_object),
        'object_sha256': sha256(data),
        'translation_unit_compile_proof': True,
        'linked_collection_proof': False,
        'physical_boot_observed': False,
        'installed': False,
    }
    with proof_path.open('x') as stream:
        json.dump(proof, stream, indent=2)
        stream.write('\n')
    return proof


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage_report', type=Path)
    parser.add_argument('compile_commands', type=Path)
    parser.add_argument('output_object', type=Path)
    args = parser.parse_args()
    print(json.dumps(compile_overlay(args.stage_report, args.compile_commands,
                                     args.output_object), indent=2))


if __name__ == '__main__':
    main()
