#!/usr/bin/env python3
"""Run the same exec and descriptor-metadata fixture on Linux and the XNU VM."""
import argparse
import json
import os
import subprocess
import sys

from prepare_oom import ABI, IMAGE, digest, run

OUT = ABI / 'out/service-exec-policy'
PROBE = ABI / 'service_boot/exec_policy_probe.c'
SUPERVISOR = ABI / 'mountnotify/run.c'
MARKER = 'LINUX_EXEC_POLICY_PASS\n'
FILES = (PROBE, SUPERVISOR, ABI / 'mountnotify/probe.c', OUT / 'probe', OUT / 'run')


def prepare():
    OUT.mkdir(exist_ok=True)
    run('xcrun', 'clang', '--target=aarch64-linux-gnu', '-ffreestanding',
        '-fno-builtin', '-fno-stack-protector', '-ffixed-x18', '-O2',
        '-Wall', '-Wextra', '-Werror', '-c', PROBE, '-o', OUT / 'probe.o')
    run('ld.lld', '-m', 'aarch64elf', '-z', 'max-page-size=16384', '--build-id=none',
        '-static', '-e', '_start', OUT / 'probe.o', '-o', OUT / 'probe')
    run('xcrun', 'clang', '-O2', '-Wall', '-Wextra', '-Werror', SUPERVISOR,
        '-o', OUT / 'run')
    log = run('docker', 'run', '--rm', '--privileged', '--network', 'none',
              '-v', f'{ABI}:/work:ro', IMAGE, 'sh', '-c',
              'cc -O2 -Wall -Wextra -Werror /work/mountnotify/run.c -o /tmp/run && '
              '/tmp/run /work/out/service-exec-policy/probe')
    if log.count(MARKER) != 1:
        raise ValueError(log)
    reference = OUT / 'linux-reference.log'
    reference.write_text(log)
    report = {'linux_image': IMAGE, 'linux_reference_pass': True,
              'files': {str(path.relative_to(ABI)): digest(path) for path in (*FILES, reference)}}
    (OUT / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(log, end='')


def native():
    sys.path[:0] = [str(ABI), str(ABI / 'installer')]
    from audit_personality import audit
    from start_vm_tty import deploy
    from vm_volume import ensure_root_idle, rpc, volume_lock
    from diagnose_oom_vm import KEYS

    uuid = rpc('/usr/sbin/sysctl', '-n', 'kern.uuid').decode().strip()
    builds = [path.parent for path in (ABI / 'out/vmapple').glob('*mounts/collection-result.json')
              if json.loads(path.read_text())['kernel_uuid'] == uuid]
    if len(builds) != 1:
        raise ValueError('expected one audited build matching the running kernel')
    source = audit(builds[0])
    fixture = json.loads((OUT / 'verification.json').read_text())
    if not fixture['linux_reference_pass'] or any(
            digest(ABI / name) != sha for name, sha in fixture['files'].items()):
        raise ValueError('reference proof is missing or fixture files changed')
    target = '/Library/RDXNU-P0/exec-policy-'
    with volume_lock():
        ensure_root_idle()
        for name in ('probe', 'run'):
            deploy(OUT / name, target + name)
            rpc('/bin/chmod', '755', target + name)
        tart = ABI / 'out/vm-tools/tart.app/Contents/MacOS/tart'
        result = subprocess.run(
            [tart, 'exec', 'rdxnu-25f80', target + 'run', target + 'probe'],
            env=dict(os.environ, TART_HOME=str(ABI / 'out/vm')),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=25, text=True)
        counts = {key: int(rpc('/usr/sbin/sysctl', '-n', 'kern.rdxnu_' + key)) for key in KEYS}
    log = OUT / 'vm.log'
    log.write_text(result.stdout)
    passed = result.returncode == 0 and result.stdout.count(MARKER) == 1 and not any(counts.values())
    report = dict(kernel_uuid=uuid, source_audit=source, fixture=fixture, status=result.returncode,
                  native_exec_policy_pass=passed, cleanup_counts=counts, log_sha256=digest(log))
    text = json.dumps(report, indent=2) + '\n'
    (OUT / 'runtime-verification.json').write_text(text)
    print(text, end='')
    print(result.stdout, end='')
    if not passed:
        raise SystemExit(1)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--native', action='store_true')
    native() if parser.parse_args().native else prepare()
