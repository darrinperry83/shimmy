#!/usr/bin/env python3
"""Link an isolated VM baseline or P0 kernel with the control's release drivers."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from stock_collection import fileset_entries

OUT = Path(__file__).resolve().parent / 'out/vmapple'

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--no-lto', action='store_true')
    parser.add_argument('--no-bti', action='store_true')
    parser.add_argument('--stack-probe-bti', action='store_true',
        help='write a separate VM collection with the verified stack-probe BTI correction')
    parser.add_argument('--configuration', choices=('DEVELOPMENT', 'RELEASE'), default='DEVELOPMENT')
    parser.add_argument('--with-svc-probe', action='store_true')
    parser.add_argument('--with-elf', action='store_true')
    parser.add_argument('--with-arch-loader', action='store_true')
    parser.add_argument('--with-linux-console', action='store_true')
    parser.add_argument('--with-linux-terminal', action='store_true')
    parser.add_argument('--with-linux-core', action='store_true')
    parser.add_argument('--with-linux-memory', action='store_true')
    parser.add_argument('--with-linux-filemap', action='store_true')
    parser.add_argument('--with-linux-files', action='store_true')
    parser.add_argument('--with-linux-paths', action='store_true', help='native O_PATH descriptors and statx')
    parser.add_argument('--with-linux-launch', action='store_true', help='native service launch controls')
    parser.add_argument('--with-linux-subreaper', action='store_true', help='native orphan adoption; not an init domain')
    parser.add_argument('--with-linux-domain', action='store_true', help='owned domain lifetime and boundaries on native IDs')
    parser.add_argument('--with-linux-mounts', action='store_true', help='native mount observation and Apple tmpfs')
    parser.add_argument('--with-linux-pid', action='store_true', help='core Linux PID 1 identities over native domains')
    parser.add_argument('--with-linux-reactor', action='store_true', help='native epoll/timerfd/signalfd batch')
    parser.add_argument('--with-linux-events', action='store_true', help='native eventfd counter and bounded ppoll')
    parser.add_argument('--with-linux-interp', action='store_true', help='native direct ELF PT_INTERP execution')
    parser.add_argument('--with-linux-process', action='store_true', help='native Linux fork and waitid lifecycle')
    parser.add_argument('--with-linux-startup', action='store_true')
    parser.add_argument('--startup-entry-mode', choices=('kdk-bridge','stock'), default='kdk-bridge')
    args = parser.parse_args()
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
        if not args.no_bti or not args.no_lto:
            parser.error('--with-elf requires --no-bti --no-lto')
    if args.with_svc_probe and args.configuration != 'DEVELOPMENT':
        parser.error('--with-svc-probe requires DEVELOPMENT')
    target = OUT / ('baseline-no-lto' if args.no_lto else 'baseline')
    if args.configuration == 'RELEASE':
        target = target.with_name(target.name + '-release')
    if args.no_bti:
        target = target.with_name(target.name + '-no-bti')
    if args.no_bti and args.stack_probe_bti:
        raise ValueError('stack-probe BTI correction belongs to the BTI-enabled variant')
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
    report = json.loads((target / 'build-result.json').read_text())
    if report.get('linux_mounts_experiment',False) != args.with_linux_mounts:
        raise ValueError('mounts profile mismatch')
    if report.get('linux_pid_experiment', False) != args.with_linux_pid:
        raise ValueError('Linux PID build option mismatch')
    if report.get('linux_domain_experiment', False) != args.with_linux_domain:
        raise ValueError('Linux domain build option mismatch')
    if report.get('linux_subreaper_experiment', False) != args.with_linux_subreaper:
        raise ValueError('Linux subreaper build option mismatch')
    if report.get('linux_core_experiment', False) != args.with_linux_core:
        raise ValueError('Linux core build option mismatch')
    if report.get('linux_memory_experiment', False) != args.with_linux_memory:
        raise ValueError('Linux memory build option mismatch')
    if report.get('linux_filemap_experiment', False) != args.with_linux_filemap:
        raise ValueError('Linux filemap build option mismatch')
    if report.get('linux_files_experiment', False) != args.with_linux_files:
        raise ValueError('Linux files build option mismatch')
    if report.get('linux_startup_experiment', False) != args.with_linux_startup:
        raise ValueError('Linux startup build option mismatch')
    if report.get('linux_paths_experiment',False) != args.with_linux_paths:
        raise ValueError('Linux paths build option mismatch')
    if report.get('linux_launch_experiment',False) != args.with_linux_launch:
        raise ValueError('Linux launch build option mismatch')
    if report.get('linux_reactor_experiment',False) != args.with_linux_reactor:
        raise ValueError('Linux reactor build option mismatch')
    if report.get('linux_events_experiment',False) != args.with_linux_events:
        raise ValueError('Linux event build option mismatch')
    if report.get('linux_interp_experiment',False) != args.with_linux_interp:
        raise ValueError('Linux interpreter build option mismatch')
    if report.get('linux_process_experiment',False) != args.with_linux_process:
        raise ValueError('Linux process build option mismatch')
    if args.with_linux_startup and report.get('startup_entry_mode','patched') != args.startup_entry_mode:
        raise ValueError('startup entry mode mismatch')
    if report['state'] != 'built' or report['svc_probe_present'] != args.with_svc_probe or not report['source_restored']:
        raise ValueError('baseline build did not complete with restored sources')
    kernel = Path(report['kernel'])
    if hashlib.sha256(kernel.read_bytes()).hexdigest() != report['kernel_sha256']:
        raise ValueError('baseline kernel changed')
    if args.with_linux_startup and args.startup_entry_mode == 'kdk-bridge':
        from startup_archive import verify_linked
        entry_verification = verify_linked(kernel.with_name(kernel.name + '.unstripped'))
    command = json.loads((OUT / 'collection-command.json').read_text())
    command[command.index('--variant-suffix') + 1] = 'release'
    command[command.index('--kernel') + 1] = str(kernel)
    collection = target / 'baseline-release-drivers.kc'
    command[command.index('--boot-path') + 1] = str(collection)
    (target / 'collection-command.json').write_text(json.dumps(command, indent=2) + '\n')
    with (target / 'collection-link.log').open('w') as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    entries = fileset_entries(collection.read_bytes())
    control = fileset_entries((OUT / 'apple-control-boot.kc').read_bytes())
    if {e['identifier'] for e in entries} != {e['identifier'] for e in control}:
        raise ValueError('baseline entry set differs from working control')
    drivers = lambda records: {e['identifier']: e['uuid'] for e in records if e['identifier'] != 'com.apple.kernel'}
    if drivers(entries) != drivers(control):
        raise ValueError('baseline release driver UUIDs differ from working control')
    kernel_uuid = re.search(r'UUID: ([A-F0-9-]+)', report['uuid_output']).group(1)
    if next(e['uuid'] for e in entries if e['identifier'] == 'com.apple.kernel') != kernel_uuid:
        raise ValueError('baseline kernel identity differs from build')
    subprocess.run(['kmutil', 'inspect', '--boot-path', str(collection), '--no-variant-extension', '--show-kernel-uuid-only'], check=True)
    result = {'collection': str(collection), 'sha256': hashlib.sha256(collection.read_bytes()).hexdigest(),
        'kernel_uuid': kernel_uuid, 'kernel_sha256': report['kernel_sha256'], 'svc_probe_present': args.with_svc_probe,
        'driver_variant': 'release', 'exact_control_driver_uuids': True, 'entry_count': len(entries), 'booted': False,
        'lto_disabled': report.get('lto_disabled', False), 'configuration': args.configuration,
        'elf_experiment': report.get('elf_experiment', False),
        'arch_loader_experiment': report.get('arch_loader_experiment', False),
        'linux_console_experiment': report.get('linux_console_experiment', False),
        'linux_terminal_experiment': report.get('linux_terminal_experiment', False),
        'linux_core_experiment': report.get('linux_core_experiment', False),
        'linux_memory_experiment': report.get('linux_memory_experiment', False),
        'linux_filemap_experiment': report.get('linux_filemap_experiment', False),
        'linux_files_experiment': report.get('linux_files_experiment', False),
        'linux_startup_experiment': report.get('linux_startup_experiment', False),
        'startup_entry_mode': report.get('startup_entry_mode'),
        'linux_paths_experiment': report.get('linux_paths_experiment',False),
        'linux_launch_experiment': report.get('linux_launch_experiment',False),
        'linux_subreaper_experiment': report.get('linux_subreaper_experiment',False),
        'linux_domain_experiment': report.get('linux_domain_experiment',False),
        'linux_pid_experiment': report.get('linux_pid_experiment',False),
        'linux_mounts_experiment': report.get('linux_mounts_experiment',False),
        'linux_reactor_experiment': report.get('linux_reactor_experiment',False),
        'linux_events_experiment': report.get('linux_events_experiment',False),
        'linux_interp_experiment': report.get('linux_interp_experiment',False),
        'linux_process_experiment': report.get('linux_process_experiment',False),
        'bti_disabled': report.get('bti_disabled', False),
        'bti_enforcement_disabled': report.get('bti_enforcement_disabled', False)}
    if args.with_linux_startup and args.startup_entry_mode == 'kdk-bridge':
        result['startup_linked_entry'] = entry_verification
    (target / 'collection-result.json').write_text(json.dumps(result, indent=2) + '\n')
    if args.stack_probe_bti:
        corrected = target / 'baseline-release-drivers-bti.kc'
        subprocess.run(['python3', str(Path(__file__).with_name('make_direct_stack_probe.py')),
            str(collection), str(kernel.with_name(kernel.name + '.unstripped')),
            str(corrected), '--mode', 'bti'], check=True)
        result['bti_collection'] = str(corrected)
        result['bti_collection_sha256'] = hashlib.sha256(corrected.read_bytes()).hexdigest()
        result['bti_full_boot_proven'] = False
        (target / 'collection-result.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))

if __name__ == '__main__':
    main()
