#!/usr/bin/env python3
"""Build the same OOM contract for the Linux reference and the XNU test VM."""
import hashlib
import json
from pathlib import Path
import subprocess

ABI = Path(__file__).resolve().parent.parent
IMAGE = 'sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'

OUT = ABI / 'out/service-oom'
SOURCE = ABI / 'service_boot/oom_probe.c'
SUPERVISOR = ABI / 'mountnotify/run.c'
BAND_SOURCE = ABI / 'service_boot/oom_band.c'
MARKER = 'LINUX_OOM_POLICY_PASS\n'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args):
    return subprocess.check_output(list(map(str, args)), text=True, timeout=50,
                                   stderr=subprocess.STDOUT)


def main():
    OUT.mkdir(exist_ok=True)
    run('xcrun', 'clang', '--target=aarch64-linux-gnu', '-ffreestanding',
        '-fno-builtin', '-fno-stack-protector', '-ffixed-x18', '-O2',
        '-Wall', '-Wextra', '-Werror', '-c', SOURCE, '-o', OUT / 'probe.o')
    run('ld.lld', '-m', 'aarch64elf', '-z', 'max-page-size=16384', '--build-id=none',
        '-static', '-e', '_start', OUT / 'probe.o', '-o', OUT / 'probe')
    for source, output in ((SUPERVISOR, 'run'), (BAND_SOURCE, 'band')):
        run('xcrun', 'clang', '-O2', '-Wall', '-Wextra', '-Werror', source,
            '-o', OUT / output)
    log = run('docker', 'run', '--rm', '--privileged', '--network', 'none',
              '-v', f'{ABI}:/work:ro', IMAGE, 'sh', '-c',
              'cc -O2 -Wall -Wextra -Werror /work/mountnotify/run.c -o /tmp/run && '
              '/tmp/run /work/out/service-oom/probe')
    (OUT / 'linux-reference.log').write_text(log)
    if log.count(MARKER) != 1:
        raise ValueError(log)
    files = (SOURCE, SUPERVISOR, BAND_SOURCE, ABI / 'mountnotify/probe.c',
             OUT / 'probe', OUT / 'run', OUT / 'band', OUT / 'linux-reference.log')
    report = {'linux_reference_pass': True, 'linux_image': IMAGE,
              'files': {str(path.relative_to(ABI)): digest(path) for path in files}}
    (OUT / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(log, end='')


if __name__ == '__main__':
    main()
