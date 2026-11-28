#!/usr/bin/env python3
"""Check uevent monitor semantics on Linux and, optionally, an audited VM."""
import argparse
import json
from pathlib import Path
import sys

from verify import IMAGE, digest, run

HERE = Path(__file__).resolve().parent
ABI = HERE.parent
OUT = ABI / 'out/sockets/uevent'


def build_probes():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, options in (('reference', []), ('native', ['-DRDXNU_CPU_EVENT'])):
        obj = OUT / (name + '.o')
        run(['xcrun', 'clang', '--target=aarch64-linux-gnu', '-ffreestanding',
             '-fno-builtin', '-fno-stack-protector', '-ffixed-x18', '-O2',
             '-Wall', '-Wextra', '-Werror', *options, '-c', HERE / 'uevent_probe.c', '-o', obj])
        run(['ld.lld', '-m', 'aarch64elf', '-z', 'max-page-size=16384', '--build-id=none',
             '-static', '-e', '_start', obj, '-o', OUT / name])
    run(['xcrun', 'clang', '-O2', '-Wall', '-Wextra', '-Werror', HERE / 'run.c',
         '-o', OUT / 'supervisor'])


def linux_reference():
    log = run(['docker', 'run', '--rm', '--privileged', '--network', 'none',
               '-v', f'{ABI}:/work:ro', IMAGE, 'sh', '-c',
               'cc -O2 -Wall -Wextra -Werror /work/sockets/run.c -o /tmp/run'
               ' && /tmp/run /work/out/sockets/uevent/reference'
               ' && /tmp/run /work/out/sockets/uevent/reference nonroot'])
    (OUT / 'linux-reference.log').write_text(log)
    if log.count('LINUX_UEVENT_MONITOR_PASS\n') != 2:
        raise ValueError(log)
    return dict(linux_monitor_pass=True, linux_image=IMAGE)


def native_vm(report):
    sys.path[:0] = [str(ABI), str(ABI / 'installer')]
    from vm_volume import ensure_root_idle, rpc, volume_lock
    from start_vm_tty import deploy
    from audit_personality import audit

    with volume_lock():
        ensure_root_idle()
        uuid = rpc('/usr/sbin/sysctl', '-n', 'kern.uuid').decode().strip()
        candidates = [
            p.parent for p in (ABI / 'out/vmapple').glob('*mounts/collection-result.json')
            if json.loads(p.read_text())['kernel_uuid'] == uuid
        ]
        if len(candidates) != 1:
            raise ValueError('live VM must match one current candidate')
        audit(candidates[0])
        dest = {name: '/Library/RDXNU-P0/uevent-' + name
                for name in ('reference', 'native', 'supervisor')}
        try:
            for name, path in dest.items():
                deploy(OUT / name, path)
            kernel = rpc(dest['supervisor'], dest['native'])
            nonroot = rpc(dest['supervisor'], dest['reference'], 'nonroot')
            log = kernel + nonroot
            (OUT / 'vm.log').write_bytes(log)
            if log.count(b'LINUX_UEVENT_MONITOR_PASS\n') != 2:
                raise ValueError(log.decode(errors='replace'))
        finally:
            rpc('/bin/rm', '-f', *dest.values())
        resources = {
            name: int(rpc('/usr/sbin/sysctl', '-n', 'kern.' + name))
            for name in ('rdxnu_socket_live', 'rdxnu_linux_domains_live', 'rdxnu_abstract_live')
        }
        if any(resources.values()):
            raise ValueError(resources)
    report.update(kernel_uuid=uuid, xnu_cpu_notification_pass=True,
                  xnu_unprivileged_monitor_pass=True, live_after_cleanup=resources)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--vm', action='store_true')
    args = parser.parse_args()
    build_probes()
    report = linux_reference()
    report['fixture_sha256'] = {
        name: digest(OUT / name) for name in ('reference', 'native', 'supervisor')
    }
    if args.vm:
        native_vm(report)
    (OUT / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
