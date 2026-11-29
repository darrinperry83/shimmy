#!/usr/bin/env python3
"""Stage a Tart kernel candidate or run a batch against the running candidate."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import time
import uuid

from vm_volume import ABI, rpc


def run(script, *args, log=None):
    started = time.monotonic()
    command = [sys.executable, str(ABI / script), *map(str, args)]
    if log is None:
        result = subprocess.run(command, cwd=ABI)
    else:
        with log.open('wb') as output:
            result = subprocess.run(command, cwd=ABI, stdout=output,
                                    stderr=subprocess.STDOUT)
    status = 'passed' if result.returncode == 0 else f'exit {result.returncode}'
    print(f'{script}: {status} in {time.monotonic() - started:.1f}s'
          + (f' ({log})' if log else ''), flush=True)
    return result.returncode


def stage(output):
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    flags = ('--no-lto', '--no-bti', '--with-linux-mounts')
    for name in ('build', 'link'):
        if run(f'{name}_vm_baseline.py', *flags,
               log=output.with_suffix(f'.{name}.log')):
            return 1
    stage_args = ['mounts', '--with-vm-agent', '--with-vm-hid-server',
                  '--defer-boot-tests']
    command = [sys.executable, str(ABI / 'stage_vm_variant.py'), *stage_args]
    started = time.monotonic()
    result = subprocess.run(command, cwd=ABI, stdout=subprocess.PIPE, check=True)
    manifest = json.loads(result.stdout)
    output.write_bytes(result.stdout)
    print(f'Staged {manifest["candidate"]["name"]} in '
          f'{time.monotonic() - started:.1f}s ({output})', flush=True)
    return 0


def wait_for_kernel(kernel, timeout):
    started = time.monotonic()
    deadline = started + max(2, timeout)
    observed = 'Tart guest agent unavailable'
    print(f'Waiting for VM kernel {kernel}', flush=True)
    while True:
        try:
            observed = rpc('/usr/sbin/sysctl', '-n', 'kern.uuid',
                           timeout=max(.1, min(2, deadline - time.monotonic())))
            observed = observed.decode().strip().upper()
        except (RuntimeError, subprocess.TimeoutExpired):
            pass
        if observed == kernel:
            print(f'Kernel confirmed in {time.monotonic() - started:.1f}s', flush=True)
            return
        remaining = deadline - time.monotonic()
        if not timeout or remaining <= 0:
            raise ValueError(f'expected kernel {kernel}, last observed: {observed}')
        time.sleep(min(.5, remaining))


def check(args):
    scripts = [script.resolve() for script in args.script]
    for script in scripts:
        if not script.is_file():
            raise ValueError(f'missing systemd fixture: {script}')
    if not (args.mount_api or scripts):
        raise ValueError('supply --mount-api or at least one systemd fixture')
    candidate = json.loads(args.manifest.read_text())['candidate']
    kernel = str(uuid.UUID(candidate['kernel_uuid'])).upper()
    wait_for_kernel(kernel, args.wait)
    started = time.monotonic()
    report = ABI / 'out/checkpoints' / kernel.lower() / ('iteration-' + uuid.uuid4().hex[:12])
    report.mkdir(parents=True)
    status = 0
    if scripts:
        trial = run('installer/vm_volume.py', '--system', '--trial', '--mount',
                    log=report / 'trial-root.log')
        status = status or trial
        if trial == 0:
            flags = ['--mount-namespaces'] if args.mount_namespaces else []
            for index, script in enumerate(scripts, 1):
                result = run('installer/qualify_systemd_vm.py', '--kernel', kernel,
                             *flags, script, log=report / f'{index}-{script.stem}.log')
                status = status or result
    if args.mount_api:
        result = run('installer/vm_volume.py', '--mount', log=report / 'installer-root.log')
        if result == 0:
            result = run('mountapi/diagnose_vm.py', log=report / 'mount-api.log')
        status = status or result
    print(f'Checks finished in {time.monotonic() - started:.1f}s ({report})', flush=True)
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest='mode', required=True)
    prepare = modes.add_parser('stage', help='build, link and stage the VMAPPLE mounts profile')
    prepare.add_argument('manifest', type=Path)
    qualify = modes.add_parser('check', help='qualify an already booted or booting candidate')
    qualify.add_argument('manifest', type=Path)
    qualify.add_argument('--wait', type=int, default=0, help='seconds to wait for the candidate UUID')
    qualify.add_argument('--mount-api', action='store_true')
    qualify.add_argument('--mount-namespaces', action='store_true')
    qualify.add_argument('script', type=Path, nargs='*')
    args = parser.parse_args()
    if args.mode == 'check' and args.wait < 0:
        parser.error('--wait must be nonnegative')
    try:
        return stage(args.manifest) if args.mode == 'stage' else check(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    raise SystemExit(main())
