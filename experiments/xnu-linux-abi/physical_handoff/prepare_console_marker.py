#!/usr/bin/env python3
"""Stage a guarded T6020 XNU console milestone in a separate source overlay.

The output is a source file for a later build, never an installed kernel.
The script does not edit the input XNU tree or any boot configuration.
"""
import argparse
import hashlib
import json
from pathlib import Path


TARGET = Path('osfmk/arm64/sptm/arm_init_sptm.c')
PLATFORM = Path('pexpert/arm/pe_init.c')
VIDEO = Path('osfmk/console/video_console.c')
BOOT_ARG = 'rdxnu_physical_stage'
MARKER = 'RDXNU PHYS STAGE: console ready'
INCLUDE_ANCHOR = '#include <kern/ecc.h>\n'
PRINT_HEADER = '#include <kern/misc_protos.h>\n'
ANCHOR = '\tPE_create_console();\n\n\t/* setup console output */\n\tPE_init_printf(FALSE);\n'
INSERT = (
    '\n\t/* Optional physical boot milestone; use normal mapped console paths. */\n'
    '\t{\n'
    '\t\tint rdxnu_stage = 0;\n'
    '\t\tif (PE_parse_boot_argn("rdxnu_physical_stage", &rdxnu_stage,\n'
    '\t\t    sizeof(rdxnu_stage)) && rdxnu_stage == 1) {\n'
    '\t\t\tstatic const char rdxnu_console_ready[] =\n'
    '\t\t\t    "RDXNU PHYS STAGE: console ready\\n";\n'
    '\t\t\tkprintf("%s", rdxnu_console_ready);\n'
    '\t\t\tprintf("%s", rdxnu_console_ready);\n'
    '\t\t}\n'
    '\t}\n'
)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def stage(xnu_root, output):
    xnu_root = xnu_root.resolve()
    output = output.resolve()
    source_path = xnu_root / TARGET
    report_path = output.with_suffix('.json')
    if xnu_root in output.parents or output.exists() or report_path.exists():
        raise ValueError('output and report must be new paths outside the input XNU tree')
    source = source_path.read_bytes()
    platform = (xnu_root / PLATFORM).read_bytes()
    video = (xnu_root / VIDEO).read_bytes()
    text = source.decode('utf-8')
    platform_text = platform.decode('utf-8')
    video_text = video.decode('utf-8')
    if (text.count(ANCHOR) != 1 or text.count(INCLUDE_ANCHOR) != 1 or
            MARKER in text or PRINT_HEADER in text):
        raise ValueError('SPTM console startup anchor is missing, duplicated, or already patched')
    console_function = platform_text.split('PE_create_console(void)', 1)
    if len(console_function) != 2 or 'PE_initialize_console(&PE_state.video' not in console_function[1].split('\nPE_current_console(', 1)[0]:
        raise ValueError('PE_create_console no longer initializes the normal XNU console')
    if ('initialize_screen(info, op);' not in platform_text or
            'ml_io_map_unmappable((vm_map_offset_t)new_vinfo.v_physaddr' not in video_text or
            'new_vinfo.v_baseaddr = newVideoVirt + boot_vinfo->v_offset' not in video_text):
        raise ValueError('normal framebuffer mapping path no longer matches the source proof')
    patched = (text.replace(INCLUDE_ANCHOR, INCLUDE_ANCHOR + PRINT_HEADER, 1)
               .replace(ANCHOR, ANCHOR + INSERT, 1).encode('utf-8'))
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        stream.write(patched)
    report = {
        'source_path': str(source_path),
        'source_sha256': sha256(source),
        'overlay_path': str(output),
        'overlay_sha256': sha256(patched),
        'platform_source_sha256': sha256(platform),
        'video_console_source_sha256': sha256(video),
        'anchor': 'after PE_create_console and PE_init_printf(FALSE)',
        'boot_argument': f'{BOOT_ARG}=1',
        'marker': MARKER,
        'added_printf_declaration_header': 'kern/misc_protos.h',
        'uses_normal_console': True,
        'direct_framebuffer_access': False,
        'source_overlay_prepared': True,
        'compile_proof': False,
        'linked_collection_proof': False,
        'physical_boot_observed': False,
        'installed': False,
    }
    with report_path.open('x') as stream:
        json.dump(report, stream, indent=2)
        stream.write('\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('xnu_root', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    print(json.dumps(stage(args.xnu_root, args.output), indent=2))


if __name__ == '__main__':
    main()
