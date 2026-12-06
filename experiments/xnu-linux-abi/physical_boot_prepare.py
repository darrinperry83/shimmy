"""Select the isolated physical init before launchd in a DEVELOPMENT build.

This is a temporary source overlay. It selects the development candidate's
first userspace process without depending on global NVRAM boot arguments;
the build driver restores the XNU checkout after compilation.
"""
from pathlib import Path


INIT_PATH = "/sbin/rdxnu-init"


def overlay(root: Path, edits: dict):
    result = dict(edits)
    # This overlay is selected only for an isolated physical DEVELOPMENT
    # candidate. Make ELF admission independent of the machine's global
    # NVRAM boot-args; the unchanged VM and non-physical sources retain their
    # explicit opt-in guard.
    header = Path(root) / "bsd/kern/rdxnu_linux_exec.h"
    if header not in result:
        raise ValueError("physical init requires the Linux ELF loader")
    before, data = result[header]
    text = data.decode()
    anchor = (
        'static bool rd_linux_enabled(void)\n'
        '{\n'
        '    int enabled = 0;\n'
        '    return PE_parse_boot_argn("rdxnu_linux_elf", &enabled, sizeof(enabled)) && enabled == 1;\n'
        '}\n'
    )
    replacement = (
        'static bool rd_linux_enabled(void)\n'
        '{\n'
        '#if DEVELOPMENT\n'
        '    return true; /* isolated physical candidate, never a shared kernel */\n'
        '#else\n'
        '    int enabled = 0;\n'
        '    return PE_parse_boot_argn("rdxnu_linux_elf", &enabled, sizeof(enabled)) && enabled == 1;\n'
        '#endif\n'
        '}\n'
    )
    if text.count(anchor) != 1:
        raise ValueError("unexpected Linux ELF opt-in source")
    result[header] = before, text.replace(anchor, replacement, 1).encode()

    domain = Path(root) / "bsd/kern/kern_sig.c"
    if domain not in result:
        raise ValueError("physical init requires Linux domain admission")
    before, data = result[domain]
    text = data.decode()
    anchor = '        if(!PE_parse_boot_argn("rdxnu_linux_elf",&error,sizeof(error))||!error)return ENOTSUP;'
    replacement = (
        '#if !DEVELOPMENT\n'
        + anchor + '\n'
        '#endif'
    )
    if text.count(anchor) != 1:
        raise ValueError("unexpected Linux domain opt-in source")
    result[domain] = before, text.replace(anchor, replacement, 1).encode()

    path = Path(root) / "bsd/kern/kern_exec.c"
    if path not in result:
        raise ValueError("physical init requires the Linux ELF exec overlay")
    before, data = result[path]
    text = data.decode()
    anchor = 'static const char * init_programs[] = {\n#if DEBUG\n'
    replacement = (
        'static const char * init_programs[] = {\n'
        '#if DEVELOPMENT\n'
        '\t"' + INIT_PATH + '",\n'
        '#endif\n'
        '#if DEBUG\n'
    )
    if text.count(anchor) != 1 or text.count(INIT_PATH):
        raise ValueError("unexpected XNU init search source")
    text = text.replace(anchor, replacement, 1)
    # The legacy launchdsuffix block runs before init_programs and can override
    # our candidate-local choice, including with launchdsuffix=release.
    anchor = '#if DEBUG || DEVELOPMENT\n\t/* Check for boot-arg suffix first */'
    replacement = '#if DEBUG\n\t/* Check for boot-arg suffix first */'
    if text.count(anchor) != 1:
        raise ValueError("unexpected XNU launchdsuffix source")
    text = text.replace(anchor, replacement, 1)
    # Any failure of this candidate's first path must be visible. ENOENT can
    # mean either a missing bootstrap or a missing dynamic linker, so it must
    # not silently fall through to launchd.
    anchor = (
        '\t\t} else if (error != ENOENT) {\n'
        '\t\t\tprintf("load_init_program: failed loading %s: errno %d\\n", '
        'init_programs[i], error);\n'
        '\t\t}\n'
    )
    replacement = (
        '\t\t}\n'
        '#if DEVELOPMENT\n'
        '\t\tif (i == 0) panic("RDXNU init exec failed, errno %d", error);\n'
        '#endif\n'
        '\t\tif (error != ENOENT) {\n'
        '\t\t\tprintf("load_init_program: failed loading %s: errno %d\\n", '
        'init_programs[i], error);\n'
        '\t\t}\n'
    )
    if text.count(anchor) != 1:
        raise ValueError("unexpected XNU init error handling")
    text = text.replace(anchor, replacement, 1)
    result[path] = before, text.encode()
    return result
