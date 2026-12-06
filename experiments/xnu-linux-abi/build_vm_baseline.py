#!/usr/bin/env python3
"""Build an isolated kernel for a pinned XNU ARM64 machine configuration.

Uses isolated output directories; never installs or boots an artifact. Restores
sleh.c in a finally block and holds the shared kernel-build lock throughout.
"""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import prepare
import startup_prepare
import linux_core_prepare
import build_kernel

HERE = Path(__file__).resolve().parent
OUT = HERE / 'out'
XNU = OUT / 'xnu'
TARGET = OUT / 'vmapple/baseline'
KERNEL_BUILD_LOCK = OUT / 'kernel-build.lock'


def target_paths(machine):
    """Retain established VMAPPLE/T6020 receipts; isolate other machines."""
    if machine == 'VMAPPLE':
        return TARGET, OUT / 'vmapple/kernel-build-result.json'
    target = OUT / machine.lower() / 'baseline'
    recipe = (OUT / 'kernel-build-result.json' if machine == 'T6020' else
              OUT / machine.lower() / 'kernel-build-result.json')
    return target, recipe


def target_recipe(machine, recipe_path, *, physical_boot, linux_startup,
                  startup_entry_mode):
    """Fail closed before applying the temporary Linux personality overlay."""
    import startup_archive
    if machine not in build_kernel.machine_configs(XNU):
        raise ValueError(f'{machine} is not a configuration in the pinned XNU source')
    if physical_boot and machine == 'VMAPPLE':
        raise ValueError('physical boot is unavailable for VMAPPLE')
    if physical_boot and startup_entry_mode != 'kdk-bridge':
        raise ValueError('physical boot requires the audited KDK entry bridge')
    if ((physical_boot or linux_startup) and startup_entry_mode == 'kdk-bridge' and
            machine not in startup_archive.SUPPORT):
        raise ValueError(f'{machine} has no pinned KDK entry bridge')
    recipe = json.loads(recipe_path.read_text())
    command = recipe['command']
    if (recipe.get('state') != 'built' or recipe.get('returncode') != 0 or
            not isinstance(command, list) or
            f'MACHINE_CONFIGS={machine}' not in command or
            'KERNEL_CONFIGS=DEVELOPMENT' not in command):
        raise ValueError(f'expected a completed {machine} development kernel recipe')
    if machine != 'VMAPPLE' and (recipe.get('machine') != machine or
                                  recipe.get('pinned_build') != build_kernel.pinned_build()):
        raise ValueError('baseline recipe is not bound to this pinned physical machine')
    kdks = [Path(value.split('=', 1)[1]) for value in command
            if value.startswith('KDKROOT=')]
    if len(kdks) != 1:
        raise ValueError('baseline kernel recipe lacks KDKROOT')
    build_kernel.validate_machine_assets(kdks[0], machine, XNU)
    return command

def elf_svc_source(source):
    """Select the Linux ABI before interpreting Darwin's scratch x16 value."""
    def once(old,new):
        nonlocal source
        if source.count(old)!=1:raise ValueError('unexpected SVC personality anchor')
        source=source.replace(old,new,1)
    once(b'if (p && rdxnu_linux_probe(state, p))',
         b'if (p && (rdxnu_linux_dispatch(state, p) || rdxnu_linux_probe(state, p)))')
    once(b'#include "rdxnu_linux_probe.h"',
         b'#include "rdxnu_linux_probe.h"\nextern bool rdxnu_linux_dispatch(arm_saved_state_t *, struct proc *);')
    block=b'''\t/* RDXNU P0: experimental, boot-gated Linux syscall entry. */
\tp = get_bsdthreadtask_info(thread);
\tif (p && (rdxnu_linux_dispatch(state, p) || rdxnu_linux_probe(state, p))) {
\t\tthread->syscalls_unix++;
\t\treturn;
\t}

'''
    once(block,b'')
    once(b'\tif (trap_no == (int)PLATFORM_SYSCALL_TRAP_NO) {',
         block+b'\tif (trap_no == (int)PLATFORM_SYSCALL_TRAP_NO) {')
    return source

def personality_edits(root, args, *, expected_revision=prepare.COMMIT):
    extra_edits = {}
    if args.with_elf:
        import elf_prepare
        extra_edits = elf_prepare.edits(root, arch_loader=args.with_arch_loader,
                                       expected_revision=expected_revision)
        if args.with_linux_console:
            import console_prepare
            extra_edits = console_prepare.overlay(root, extra_edits)
        if args.with_linux_terminal:
            import terminal_prepare
            extra_edits = terminal_prepare.overlay(root, extra_edits)
        if args.with_linux_core:
            import linux_core_prepare
            extra_edits = linux_core_prepare.overlay(root, extra_edits)
        if args.with_linux_memory:
            import memory_prepare
            extra_edits = memory_prepare.overlay(root, extra_edits)
        if args.with_linux_files:
            import files_prepare
            extra_edits = files_prepare.overlay(root, extra_edits)
        if args.with_linux_startup:
            import startup_prepare
            extra_edits = startup_prepare.overlay(root, extra_edits, entry_mode=args.startup_entry_mode)
        if args.with_linux_paths:
            import paths_prepare
            extra_edits = paths_prepare.overlay(root, extra_edits)
        if args.with_linux_process:
            import process_prepare
            extra_edits = process_prepare.overlay(root, extra_edits)
        if args.with_linux_interp:
            import interp_prepare
            extra_edits = interp_prepare.overlay(root, extra_edits)
        if args.with_linux_events:
            import events_prepare
            extra_edits = events_prepare.overlay(root, extra_edits)
        if args.with_linux_reactor:
            import reactor_prepare
            extra_edits = reactor_prepare.overlay(root, extra_edits)
        if args.with_linux_launch:
            import launch_prepare
            extra_edits = launch_prepare.overlay(root, extra_edits)
        if args.with_linux_subreaper:
            import init_prepare
            extra_edits = init_prepare.overlay(root, extra_edits)
        if args.with_linux_domain:
            import domain_prepare
            extra_edits = domain_prepare.overlay(root, extra_edits)
        if args.with_linux_pid:
            import pid_prepare
            extra_edits = pid_prepare.overlay(root, extra_edits)
        if args.with_linux_mounts:
            import mounts_prepare
            extra_edits = mounts_prepare.overlay(root, extra_edits)
        if args.with_physical_boot:
            import physical_boot_prepare
            extra_edits = physical_boot_prepare.overlay(root, extra_edits)
    return extra_edits

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--no-lto', action='store_true', help='isolate the reference build recipe LTO setting')
    parser.add_argument('--no-bti', action='store_true',
        help='isolated diagnostic variant without BTI generation or enforcement')
    parser.add_argument('--machine', default='VMAPPLE',
                        help='pinned XNU ARM64 machine configuration')
    parser.add_argument('--configuration', choices=('DEVELOPMENT', 'RELEASE'), default='DEVELOPMENT')
    parser.add_argument('--with-svc-probe', action='store_true',
        help='retain the P0 dispatch in an isolated DEVELOPMENT build')
    parser.add_argument('--with-elf', action='store_true', help='isolated DEVELOPMENT M1 ELF experiment')
    parser.add_argument('--with-arch-loader', action='store_true')
    parser.add_argument('--with-linux-console', action='store_true')
    parser.add_argument('--with-linux-terminal', action='store_true')
    parser.add_argument('--with-linux-core', action='store_true', help='isolated opt-in freestanding Linux-core host test')
    parser.add_argument('--with-linux-memory', action='store_true', help='XNU-backed Linux memory personality test')
    parser.add_argument('--with-linux-filemap', action='store_true', help='private file mapping and fixed replacement test')
    parser.add_argument('--with-linux-files', action='store_true', help='native descriptor/path and Linux stat ABI test')
    parser.add_argument('--with-linux-paths', action='store_true', help='native O_PATH descriptors and statx')
    parser.add_argument('--with-linux-launch', action='store_true', help='native service launch controls')
    parser.add_argument('--with-linux-subreaper', action='store_true', help='native orphan adoption; not an init domain')
    parser.add_argument('--with-linux-domain', action='store_true', help='owned domain lifetime and boundaries on native IDs')
    parser.add_argument('--with-linux-mounts', action='store_true', help='native mount observation and Apple tmpfs')
    parser.add_argument('--with-linux-pid', action='store_true', help='core Linux PID 1 identities over native domains')
    parser.add_argument('--with-physical-boot', action='store_true',
                        help='experimental physical DEVELOPMENT init path; compilation is not boot proof')
    parser.add_argument('--with-linux-reactor', action='store_true', help='native epoll/timerfd/signalfd batch')
    parser.add_argument('--with-linux-events', action='store_true', help='native eventfd counter and bounded ppoll')
    parser.add_argument('--with-linux-interp', action='store_true', help='native direct ELF PT_INTERP execution')
    parser.add_argument('--with-linux-process', action='store_true', help='native Linux fork and waitid lifecycle')
    parser.add_argument('--with-linux-startup', action='store_true', help='heap, native TLS preservation and libc startup')
    parser.add_argument('--startup-entry-mode', choices=('kdk-bridge','stock'), default='kdk-bridge',
                        help='startup diagnostic: preserve KDK entry with TLS hooks or use stock calls')
    args = parser.parse_args()
    args.machine = args.machine.upper()
    if not re.fullmatch(r'(?:T[0-9]{4}|VMAPPLE)', args.machine):
        parser.error('--machine must be an XNU ARM64 machine configuration')
    if args.with_physical_boot and args.machine == 'VMAPPLE':
        parser.error('--with-physical-boot requires a physical machine configuration')
    if args.with_physical_boot and not args.with_linux_mounts:
        parser.error('--with-physical-boot requires --with-linux-mounts')
    if args.with_physical_boot and args.startup_entry_mode != 'kdk-bridge':
        parser.error('--with-physical-boot requires --startup-entry-mode kdk-bridge')
    if args.with_linux_mounts:
        args.with_linux_pid = True
    if args.with_linux_pid:
        args.with_linux_domain = True
    if args.with_linux_domain:
        args.with_linux_subreaper = True
    if args.with_linux_subreaper:
        args.with_linux_launch = True
    if args.with_linux_launch:
        args.with_linux_reactor = True
    if args.with_linux_reactor:
        args.with_linux_events = True
    if args.with_linux_events:
        args.with_linux_interp = True
    if args.with_linux_interp:
        args.with_linux_process = True
    if args.with_linux_process:
        args.with_linux_paths = True
    if args.with_linux_paths:
        args.with_linux_startup = True
    if args.with_linux_startup:
        args.with_linux_files = True
    if args.with_linux_files:
        args.with_linux_filemap = True
    if args.with_linux_filemap:
        args.with_linux_memory = True
    if args.with_linux_core and args.with_linux_memory:
        parser.error('the hosted Linux-core and XNU memory experiments are separate variants')
    if args.with_linux_core or args.with_linux_memory:
        args.with_linux_terminal = True
    if args.with_linux_terminal:
        args.with_linux_console = True
    if args.with_linux_console:
        args.with_arch_loader = True
    if args.with_arch_loader:
        args.with_elf = True
    if args.with_elf:
        args.with_svc_probe = True
        if not args.no_lto or (args.machine == 'VMAPPLE' and not args.no_bti):
            parser.error('--with-elf requires --no-lto and, on VMAPPLE, --no-bti')
    if args.with_svc_probe and args.configuration != 'DEVELOPMENT':
        parser.error('--with-svc-probe requires DEVELOPMENT')
    target, baseline_recipe = target_paths(args.machine)
    if args.no_lto:
        target = target.with_name(target.name + '-no-lto')
    if args.configuration == 'RELEASE':
        target = target.with_name(target.name + '-release')
    if args.no_bti:
        target = target.with_name(target.name + '-no-bti')
    if args.with_svc_probe:
        target = target.with_name(target.name + '-svc-probe')
    if args.with_elf:
        target = target.with_name(target.name + '-elf')
    if args.with_arch_loader:
        target = target.with_name(target.name + '-arch-loader')
    if args.with_linux_console:
        target = target.with_name(target.name + '-linux-console')
    if args.with_linux_terminal:
        target = target.with_name(target.name + '-terminal')
    if args.with_linux_core:
        target = target.with_name(target.name + '-linux-core')
    if args.with_linux_memory:
        target = target.with_name(target.name + '-memory')
    if args.with_linux_filemap:
        target = target.with_name(target.name + '-filemap')
    if args.with_linux_files:
        target = target.with_name(target.name + '-files')
    if args.with_linux_startup:
        target = target.with_name(target.name + '-startup')
        if args.startup_entry_mode != 'patched':
            target = target.with_name(target.name + '-' + args.startup_entry_mode)
    if args.with_linux_paths:
        target = target.with_name(target.name + '-paths')
    if args.with_linux_process:
        target = target.with_name(target.name + '-process')
    if args.with_linux_interp:
        target = target.with_name(target.name + '-interp')
    if args.with_linux_events:
        target = target.with_name(target.name + '-events')
    if args.with_linux_reactor:
        target = target.with_name(target.name + '-reactor')
    if args.with_linux_launch:
        target = target.with_name(target.name + '-launch')
    if args.with_linux_subreaper:
        target = target.with_name(target.name + '-subreaper')
    if args.with_linux_domain:
        target = target.with_name(target.name + '-domain')
    if args.with_linux_pid:
        target = target.with_name(target.name + '-pid')
    if args.with_linux_mounts:
        target = target.with_name(target.name + '-mounts')
    if args.with_physical_boot:
        target = target.with_name(target.name + '-physical-boot')
    target.mkdir(parents=True, exist_ok=True)
    with KERNEL_BUILD_LOCK.open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        command = list(target_recipe(args.machine, baseline_recipe,
                                     physical_boot=args.with_physical_boot,
                                     linux_startup=args.with_linux_startup,
                                     startup_entry_mode=args.startup_entry_mode))
        source = XNU / prepare.SLEH
        original = subprocess.check_output(['git', '-C', str(XNU), 'show', f'HEAD:{prepare.SLEH}'])
        saved = source.read_bytes()
        build_source = saved if args.with_svc_probe else original
        if saved != prepare.patched(original).encode():
            raise ValueError('unexpected SVC source; refusing to replace it')
        extra_edits = personality_edits(XNU, args)
        if args.with_elf:
            build_source = elf_svc_source(build_source)
        bti_header = XNU / 'pexpert/pexpert/arm64/apple_arm64_common.h'
        saved_bti = bti_header.read_bytes()
        changed_bti = saved_bti
        if args.no_bti:
            anchor = b'#define BTI_ENFORCED 1'
            if saved_bti.count(anchor) != 1:
                raise ValueError('unexpected BTI enforcement header')
            changed_bti = saved_bti.replace(anchor, b'#define BTI_ENFORCED 0 /* RDXNU diagnostic only */')
        command[command.index('KERNEL_CONFIGS=DEVELOPMENT')] = f'KERNEL_CONFIGS={args.configuration}'
        command += [f'OBJROOT={target / "obj"}', f'SYMROOT={target / "sym"}', f'DSTROOT={target / "dst"}']
        if args.no_lto:
            command.append('BUILD_LTO=0')
        if args.no_bti:
            command.append('BTI_BUILD=0')
        if args.with_linux_core:
            core, core_report = linux_core_prepare.verified_core()
            command.append(f'LD_KERNEL_LIBS=-lcc_kext {core}')
        if args.with_linux_startup and args.startup_entry_mode != 'stock':
            kdk = next(value.split('=',1)[1] for value in command if value.startswith('KDKROOT='))
            support, support_report = startup_prepare.support_archive(target, kdk, args.machine)
            command.append(f'RDXNU_KERNEL_SUPPORT_ARCHIVE={support}')
        report = {'command': command, 'svc_probe_present': args.with_svc_probe,
                  'svc_source_sha256': hashlib.sha256(build_source).hexdigest(),
                  'other_prepared_build_support_retained': True, 'state': 'building',
                  'source_restored': False, 'booted': False, 'boot_qualified': False,
                  'kernel_collection_linked': False, 'driver_compatibility_proven': False,
                  'lto_disabled': args.no_lto,
                  'machine': args.machine, 'configuration': args.configuration, 'bti_disabled': args.no_bti}
        report['bti_enforcement_disabled'] = args.no_bti
        report['elf_experiment'] = args.with_elf
        report['arch_loader_experiment'] = args.with_arch_loader
        report['linux_console_experiment'] = args.with_linux_console
        report['linux_terminal_experiment'] = args.with_linux_terminal
        report['linux_core_experiment'] = args.with_linux_core
        report['linux_memory_experiment'] = args.with_linux_memory
        report['linux_filemap_experiment'] = args.with_linux_filemap
        report['linux_files_experiment'] = args.with_linux_files
        report['linux_startup_experiment'] = args.with_linux_startup
        report['linux_paths_experiment'] = args.with_linux_paths
        report['linux_launch_experiment'] = args.with_linux_launch
        report['linux_subreaper_experiment'] = args.with_linux_subreaper
        report['linux_domain_experiment'] = args.with_linux_domain
        report['linux_pid_experiment'] = args.with_linux_pid
        report['linux_mounts_experiment'] = args.with_linux_mounts
        report['physical_boot_experiment'] = args.with_physical_boot
        report['linux_reactor_experiment'] = args.with_linux_reactor
        report['linux_events_experiment'] = args.with_linux_events
        report['linux_interp_experiment'] = args.with_linux_interp
        report['linux_process_experiment'] = args.with_linux_process
        report['startup_entry_mode'] = args.startup_entry_mode if args.with_linux_startup else None
        if args.with_linux_startup and args.startup_entry_mode != 'stock':
            report['startup_support_archive'] = support_report
        if args.with_linux_core:
            report['linux_core_sha256'] = core_report['core_sha256']
        report['elf_source_sha256'] = {str(path.relative_to(XNU)): hashlib.sha256(after).hexdigest()
                                     for path, (before, after) in extra_edits.items()}
        result = target / 'build-result.json'
        try:
            previous = json.loads(result.read_text())
        except (FileNotFoundError, json.JSONDecodeError):
            previous = {}
        cached_times = {}
        if (previous.get('state') == 'built' and previous.get('source_restored')
                and previous.get('kernel_sha256') and previous.get('command') == command):
            cached_times = previous.get('overlay_times', {})
        original_times = {}
        overlay_times = {}

        def apply_overlay(path, data, existed):
            key = str(path.relative_to(XNU))
            if existed:
                stat = path.stat()
                original_times[path] = (stat.st_atime_ns, stat.st_mtime_ns)
            path.write_bytes(data)
            digest = hashlib.sha256(data).hexdigest()
            cached = cached_times.get(key, {})
            # Identical inputs in the same object tree keep their timestamps
            # so make can distinguish real edits from a reapplied overlay.
            if cached.get('sha256') == digest:
                os.utime(path, ns=(path.stat().st_atime_ns, cached['mtime_ns']))
            overlay_times[key] = {'sha256': digest, 'mtime_ns': path.stat().st_mtime_ns}

        def restore_overlay(path, data):
            path.write_bytes(data)
            os.utime(path, ns=original_times[path])

        try:
            for path, (before, after) in extra_edits.items():
                apply_overlay(path, after, before is not None)
            apply_overlay(source, build_source, True)
            if args.no_bti:
                apply_overlay(bti_header, changed_bti, True)
            report['overlay_times'] = overlay_times
            result.write_text(json.dumps(report, indent=2) + '\n')
            with (target / 'build.log').open('w') as log:
                code = subprocess.run(command, cwd=XNU, stdout=log, stderr=subprocess.STDOUT).returncode
            report.update(returncode=code, state='built' if code == 0 else 'failed')
            if code:
                raise RuntimeError(f'baseline build failed ({code}); see {target / "build.log"}')
            if args.with_linux_startup and args.startup_entry_mode != 'stock':
                report['startup_assembly_offsets'] = startup_prepare.verify_offsets(target, args.machine)
            kernel = target / f'obj/{args.configuration}_ARM64_{args.machine}/kernel.{args.configuration.lower()}.{args.machine.lower()}'
            data = kernel.read_bytes()
            if (b'rdxnu_linux_probe' in data) != args.with_svc_probe:
                raise ValueError('kernel probe string disagrees with requested variant')
            if args.with_linux_startup and args.startup_entry_mode == 'kdk-bridge':
                from startup_archive import verify_linked
                report['startup_linked_entry'] = verify_linked(
                    kernel.with_name(kernel.name + '.unstripped'), args.machine)
            report.update(kernel=str(kernel), kernel_sha256=hashlib.sha256(data).hexdigest(),
                uuid_output=subprocess.check_output(['xcrun', 'dwarfdump', '--uuid', str(kernel)], text=True).strip())
        finally:
            for path, (before, after) in extra_edits.items():
                if path.read_bytes() != after:
                    raise RuntimeError(f"ELF source changed during build: {path}")
                if before is None:
                    path.unlink()
                else:
                    restore_overlay(path, before)
            if bti_header.read_bytes() != changed_bti:
                raise RuntimeError('BTI header changed during build; refusing concurrent overwrite')
            if args.no_bti:
                restore_overlay(bti_header, saved_bti)
            if source.read_bytes() != build_source:
                raise RuntimeError('SVC source changed during build; refusing to overwrite concurrent edits')
            restore_overlay(source, saved)
            report['source_restored'] = (source.read_bytes() == saved and bti_header.read_bytes() == saved_bti
                and all((not path.exists()) if before is None else path.read_bytes() == before
                        for path, (before, after) in extra_edits.items()))
            result.write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report, indent=2))

if __name__ == '__main__':
    main()
