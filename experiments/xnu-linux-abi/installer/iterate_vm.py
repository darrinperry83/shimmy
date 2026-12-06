#!/usr/bin/env python3
"""Stage a Tart kernel candidate or verify the running candidate from the host."""
import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import uuid

from start_vm_tty import OUT as TERMINAL, deploy, status as console_status
from vm_volume import ABI, SYSTEM_TARGET, TARGET, ensure_root_idle, rpc, trial_slot, volume_lock


BOOT_COMPLETE = re.compile(rb'^Startup finished in .*\.$', re.MULTILINE)
BOOT_FAILURE = re.compile(
    rb'^.*(?:Failed with result |failed with exit status |\[FAILED\]).*$', re.MULTILINE,
)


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
    kernel = candidate_uuid(args.manifest)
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


def candidate_uuid(manifest):
    candidate = json.loads(manifest.read_text())['candidate']
    return str(uuid.UUID(candidate['kernel_uuid'])).upper()


@contextmanager
def boot_status_unit(root, role):
    tag = 'rdxnu-boot-status-' + uuid.uuid4().hex[:12]
    guest_dir = '/root/' + tag
    remote = root + guest_dir
    unit = root + '/etc/systemd/system/' + tag + '.service'
    link = root + '/etc/systemd/system/multi-user.target.wants/' + tag + '.service'
    with volume_lock():
        ensure_root_idle()
        for name in (remote, unit, link):
            rpc('/bin/test', '!', '-e', name)
            rpc('/bin/test', '!', '-L', name)
        rpc('/bin/mkdir', '-m', '700', remote)
        try:
            deploy(ABI / 'installer/boot_status.sh', remote + '/run')
            with tempfile.TemporaryDirectory() as tmp:
                fixture = Path(tmp) / (tag + '.service')
                fixture.write_text(
                    '[Unit]\nDefaultDependencies=no\nAfter=systemd-journald.service\n'
                    '[Service]\nType=simple\n'
                    f'ExecStart=/usr/bin/bash {guest_dir}/run {role}\n')
                deploy(fixture, unit)
            rpc('/bin/ln', '-s', '../' + tag + '.service', link)
        except Exception:
            rpc('/bin/rm', '-f', link, unit)
            rpc('/bin/rm', '-rf', remote)
            raise
    try:
        yield remote
    finally:
        with volume_lock():
            rpc('/bin/rm', '-f', link, unit)
            rpc('/bin/rm', '-rf', remote)


def check_boot_status(remote, report, role, timeout):
    deadline = time.monotonic() + timeout
    while True:
        try:
            complete = rpc('/bin/cat', remote + '/complete', timeout=3).decode().strip()
        except RuntimeError:
            complete = None
        if complete == role:
            break
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            print(f'No completed systemd report within {timeout}s ({report})', flush=True)
            return 1
        time.sleep(min(.5, remaining))

    files = ['pid-one', 'system-state', 'finish-time', 'target', 'target-state',
             'failed-units', 'journal-errors', 'networkd-state', 'resolved-state']
    if role == 'installer':
        files.append('readiness')
    status = {name: rpc('/bin/cat', remote + '/' + name) for name in files}
    for name, value in status.items():
        (report / name).write_bytes(value)
    print(f'{role} systemd state={status["system-state"].decode().strip()}, '
          f'failed units={len(status["failed-units"].splitlines())}, '
          f'journal errors={len(status["journal-errors"].splitlines())} ({report})', flush=True)
    finished = status['finish-time'].strip()
    active_units = all(status[name].strip() == b'active' for name in
                       ('target-state', 'networkd-state', 'resolved-state'))
    return 0 if (status['pid-one'].strip() == b'systemd' and
                 status['system-state'].strip() == b'running' and
                 active_units and
                 finished.isdigit() and int(finished) > 0 and
                 not status['failed-units'].strip() and not status['journal-errors'].strip() and
                 status.get('readiness', b'active').strip() == b'active') else 1


def installer(args):
    kernel = candidate_uuid(args.manifest)
    wait_for_kernel(kernel, args.wait)
    if args.both:
        if run('installer/start_vm_tty.py', '--stop'):
            return 1
        recovery = check_root_boot(args, kernel, installed=False)
        if run('installer/start_vm_tty.py', '--stop'):
            return 1
        installed = check_root_boot(args, kernel, installed=True)
        return recovery or installed
    return check_root_boot(args, kernel, installed=args.installed)


def check_root_boot(args, kernel, *, installed):
    role = 'installed' if installed else 'installer'
    report = (ABI / 'out/checkpoints' / kernel.lower()
              / (role + '-' + uuid.uuid4().hex[:12]))
    report.mkdir(parents=True)
    if args.network_interface:
        system = ['--system'] if installed else []
        trial = ['--trial-slot', args.trial_slot] if installed and args.trial_slot else []
        if run('installer/vm_volume.py', *system, *trial, '--mount', log=report / 'root.log'):
            return 1
        root = SYSTEM_TARGET if installed else TARGET
        installed_args = ['--installed'] if installed else []
        with boot_status_unit(root, role) as remote:
            if run('installer/start_vm_tty.py', '--start', '--systemd', *installed_args, *trial,
                   '--network-interface', args.network_interface, log=report / 'launch.log'):
                return 1
            with volume_lock():
                wait_for_kernel(kernel, 0)
                result = check_boot_status(remote, report, role, args.settle_timeout)
                log = rpc('/bin/cat', '/var/tmp/rdxnu-tty-console.log')
                (report / 'console.log').write_bytes(log)
                failures = BOOT_FAILURE.findall(log.replace(b'\r', b''))
                for line in failures:
                    print(line.decode(errors='replace'))
                return result or int(bool(failures))

    with volume_lock():
        launch = TERMINAL / 'vm-console-start.json'
        session = json.loads(launch.read_text())
        if (session['kernel_uuid'].upper() != kernel or session['root_role'] != 'installer'
                or session['session_mode'] != 'systemd' or not session['console_started']):
            raise ValueError('the recorded console is not a verified installer session for this kernel')
        if 'state = running' not in console_status():
            raise ValueError('the installer console is not running')
        wait_for_kernel(kernel, 0)
        started = time.monotonic()
        while True:
            log = rpc('/bin/cat', '/var/tmp/rdxnu-tty-console.log', timeout=3)
            lines = log.replace(b'\r', b'')
            finished = BOOT_COMPLETE.search(lines)
            remaining = args.settle_timeout - (time.monotonic() - started)
            if finished or remaining <= 0:
                break
            time.sleep(min(.5, remaining))

    log_file = report / 'console.log'
    log_file.write_bytes(log)
    boot = lines[:finished.end()] if finished else lines
    ready = b'RDXNU_ARCH_INSTALLER_INIT_READY' in boot
    failures = [line.decode(errors='replace') for line in BOOT_FAILURE.findall(boot)]
    print(f'Installer readiness={ready}, systemd startup settled={bool(finished)} '
          f'({time.monotonic() - started:.1f}s, {log_file})', flush=True)
    for line in failures:
        print(line)
    return 0 if ready and finished and not failures else 1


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
    settle = modes.add_parser('installer', help='capture and check the settled installer boot')
    settle.add_argument('manifest', type=Path)
    settle.add_argument('--wait', type=int, default=0, help='seconds to wait for the candidate UUID')
    settle.add_argument('--settle-timeout', type=int, default=60,
                        help='seconds to wait for systemd to finish startup')
    settle.add_argument('--network-interface',
                        help='mount and start the installer with this native VM interface; omit to inspect a running installer')
    roots = settle.add_mutually_exclusive_group()
    roots.add_argument('--installed', action='store_true', help='boot the installed root')
    roots.add_argument('--both', action='store_true', help='check recovery and installed boots in one VM session')
    settle.add_argument('--trial-slot', type=trial_slot, help='use a named trial as the installed root')
    args = parser.parse_args()
    if args.mode != 'stage' and args.wait < 0:
        parser.error('--wait must be nonnegative')
    if args.mode == 'installer' and args.settle_timeout < 0:
        parser.error('--settle-timeout must be nonnegative')
    if args.mode == 'installer':
        if (args.installed or args.both) and not args.network_interface:
            parser.error('--installed and --both require --network-interface')
        if args.trial_slot and not (args.installed or args.both):
            parser.error('--trial-slot requires --installed or --both')
    try:
        if args.mode == 'stage':
            return stage(args.manifest)
        return check(args) if args.mode == 'check' else installer(args)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    raise SystemExit(main())
