"""Offline, source-level markers for a separate T6020 physical boot build.

This module only computes temporary XNU source edits. The build driver applies
and restores them in an isolated XNU copy; nothing here stages a boot object.
"""

from pathlib import Path
import hashlib


ARM = Path('osfmk/arm64/sptm/arm_init_sptm.c')
BSD = Path('bsd/kern/bsd_init.c')
PE = Path('pexpert/arm/pe_init.c')
VIDEO = Path('osfmk/console/video_console.c')
CONSOLE_MARKER = 'RDXNU DIAG C1 console initialized'
PRE_ROOT_MARKER = 'RDXNU DIAG M1 pre-root mount'
POST_ROOT_MARKER = 'RDXNU DIAG M2 root mounted'

CONSOLE_ANCHOR = '\tPE_create_console();\n\n\t/* setup console output */\n\tPE_init_printf(FALSE);\n'
ROOT_ANCHOR = '\t\tbsd_init_kprintf("vfs_mountroot\\n");\n\t\tif (0 == (err = vfs_mountroot())) {\n'
POST_ROOT_ANCHOR = '\t}\n\n\tIOSecureBSDRoot(rootdevice);\n'


def digest(value):
    return hashlib.sha256(value).hexdigest()


def overlay(root: Path, edits: dict):
    """Add marker edits to a temporary personality overlay, fail closed."""
    root = Path(root).resolve()
    result = dict(edits)
    pe = (root / PE).read_bytes()
    video = (root / VIDEO).read_bytes()
    # The text-mode request is meaningful only with the normal mapped XNU
    # framebuffer and the later vcattach acquisition/replay path.
    if (b'PE_initialize_console(&PE_state.video, kPEGraphicsMode);' not in pe or
            b'PE_initialize_console(&PE_state.video, kPETextMode);' not in pe or
            b'new_vinfo.v_baseaddr = newVideoVirt + boot_vinfo->v_offset' not in video or
            b'newVideoVirt = ml_io_map_unmappable(' not in video or
            b'if (gc_graphics_boot == FALSE) {' not in video or
            b'initialize_screen(NULL, kPEAcquireScreen);' not in video):
        raise ValueError('reviewed mapped-console or vcattach replay path changed')

    arm_path = root / ARM
    arm_before, arm_data = result.get(arm_path, (arm_path.read_bytes(), arm_path.read_bytes()))
    arm_text = arm_data.decode('utf-8')
    if (arm_text.count(CONSOLE_ANCHOR) != 1 or
            arm_text.count('#include <kern/ecc.h>\n') != 1 or
            CONSOLE_MARKER in arm_text or
            '#include <kern/misc_protos.h>\n' in arm_text):
        raise ValueError('console source anchor changed or marker already applied')
    arm_text = arm_text.replace('#include <kern/ecc.h>\n',
                                '#include <kern/ecc.h>\n#include <kern/misc_protos.h>\n', 1)
    arm_text = arm_text.replace(CONSOLE_ANCHOR, CONSOLE_ANCHOR +
        '\n\t/* Diagnostic: make the mapped console visible without boot arguments.\n'
        '\t * vcattach acquires text mode and replays this buffered printf. */\n'
        '\tPE_initialize_console(NULL, kPETextMode);\n'
        '\tprintf("' + CONSOLE_MARKER + '\\n");\n', 1)
    result[arm_path] = (arm_before, arm_text.encode('utf-8'))

    bsd_path = root / BSD
    bsd_before, bsd_data = result.get(bsd_path, (bsd_path.read_bytes(), bsd_path.read_bytes()))
    bsd_text = bsd_data.decode('utf-8')
    if (bsd_text.count(ROOT_ANCHOR) != 1 or
            bsd_text.count(POST_ROOT_ANCHOR) != 1 or
            PRE_ROOT_MARKER in bsd_text or POST_ROOT_MARKER in bsd_text):
        raise ValueError('BSD root-mount source anchor changed or marker already applied')
    bsd_text = bsd_text.replace(ROOT_ANCHOR,
        '\t\tprintf("' + PRE_ROOT_MARKER + '\\n");\n' + ROOT_ANCHOR, 1)
    bsd_text = bsd_text.replace(POST_ROOT_ANCHOR,
        '\t}\n\tprintf("' + POST_ROOT_MARKER + '\\n");\n\n\tIOSecureBSDRoot(rootdevice);\n', 1)
    result[bsd_path] = (bsd_before, bsd_text.encode('utf-8'))
    return result


def receipt(root, edits):
    """Record exactly which source bytes the marker build is to compile."""
    values = {}
    for relative in (ARM, BSD):
        before, after = edits[Path(root).resolve() / relative]
        values[str(relative)] = {
            'base_sha256': digest(before),
            'overlay_sha256': digest(after),
            'markers': [marker for marker in
                        (CONSOLE_MARKER, PRE_ROOT_MARKER, POST_ROOT_MARKER)
                        if marker.encode() in after],
        }
    return {'markers': values, 'text_mode_requested': True,
            'boot_argument_required': False, 'physical_boot_observed': False,
            'installed': False}
