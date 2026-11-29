#!/usr/bin/env python3
"""Run a headless systemd check in the installed Tart trial root."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import uuid

from start_vm_tty import deploy, digest
from vm_volume import (
    ABI, SYSTEM_TARGET, TRIAL_MANIFEST, TRIAL_NAME, container, ensure_root_idle,
    prepare_resolver_loopback, rpc, verify, volume_lock,
)

PID = ABI / 'out/pid'
MOUNT_NAMESPACES = 'kern.rdxnu_linux_mount_namespaces'
SPAWN = 'kern.rdxnu_linux_vfork'


def qualify(script, kernel, mount_namespaces):
    ensure_root_idle()
    volume = json.loads(TRIAL_MANIFEST.read_text())
    verify(volume, container(), name=TRIAL_NAME, target=SYSTEM_TARGET)
    if volume.get('install_state') != 'configured':
        raise ValueError('the trial root must be configured')
    if rpc('/usr/sbin/sysctl', '-n', 'kern.uuid').decode().strip().upper() != kernel:
        raise ValueError('unexpected VM kernel UUID')
    if rpc('/usr/sbin/sysctl', '-n', 'kern.rdxnu_linux_domains_live').strip() != b'0':
        raise ValueError('an existing Linux domain is active')

    fixture = json.loads((PID / 'verification.json').read_text())
    tag = 'rdxnu-check-' + uuid.uuid4().hex[:12]
    report = ABI / 'out/checkpoints' / kernel.lower() / tag
    report.mkdir(parents=True)
    guest = '/root/' + tag
    root = SYSTEM_TARGET + guest
    probe = SYSTEM_TARGET + '/usr/bin/pid-probe'
    manager = '/Library/RDXNU-P0/' + tag
    for path in (root, probe, manager):
        rpc('/bin/test', '!', '-e', path)
        rpc('/bin/test', '!', '-L', path)

    elf = PID / 'pid-probe'
    if digest(elf) != fixture['linux_elf_sha256']:
        raise ValueError('PID 1 ELF fixture changed')
    keys = (SPAWN, MOUNT_NAMESPACES)
    previous = {key: rpc('/usr/sbin/sysctl', '-n', key).decode().strip() for key in keys}
    if any(value not in ('0', '1') for value in previous.values()):
        raise ValueError('unexpected syscall gate state')
    env = dict(os.environ, TART_HOME=str(ABI / 'out/vm'))
    tart = str(ABI / 'out/vm-tools/tart.app/Contents/MacOS/tart')
    commandline = (f'systemd.unit=kernel-command-line.target systemd.run={guest}/run '
                   'systemd.run_success_action=none systemd.run_failure_action=none')
    installed = []
    try:
        installed.append(probe)
        deploy(elf, probe)
        rpc('/bin/mkdir', '-m', '700', root)
        installed.append(root)
        with tempfile.TemporaryDirectory() as tmp:
            supervisor = Path(tmp) / 'pid-manager-run'
            subprocess.run(['xcrun', 'clang', '-O2', '-Wall', '-Wextra', '-Werror',
                            str(ABI / 'pid/manager.c'), '-o', str(supervisor)], check=True)
            installed.append(manager)
            deploy(supervisor, manager)
            runner = Path(tmp) / 'run'
            runner.write_text(
                '#!/usr/bin/bash\n'
                f'cd {guest} || exit 1\n'
                'systemctl start dbus.service || exit 1\n'
                'echo ready > ready\n'
                'for (( i=0; i<100; i++ )); do [[ -e go ]] && break; sleep .1; done\n'
                '[[ -e go ]] || exit 124\n'
                './test > result.log 2>&1\n'
                'rc=$?\n'
                'printf "%d\\n" "$rc" > result.tmp\n'
                'mv result.tmp result.status\n'
                'exit "$rc"\n')
            deploy(runner, root + '/run')
            deploy(script, root + '/test')
        rpc('/bin/chmod', '755', manager, probe, root + '/run', root + '/test')
        prepare_resolver_loopback()
        rpc('/usr/sbin/sysctl', SPAWN + '=1', MOUNT_NAMESPACES + '=0')
        with (report / 'console.log').open('wb') as output:
            args = [tart, 'exec', 'rdxnu-25f80', manager, SYSTEM_TARGET, 'console',
                    commandline, root + '/result.status']
            with subprocess.Popen(args, env=env, stdout=output, stderr=subprocess.STDOUT) as process:
                deadline = time.monotonic() + 16
                while process.poll() is None and time.monotonic() < deadline:
                    try:
                        rpc('/bin/test', '-f', root + '/ready')
                    except RuntimeError:
                        time.sleep(.2)
                    else:
                        if mount_namespaces:
                            rpc('/usr/sbin/sysctl', MOUNT_NAMESPACES + '=1')
                        rpc('/usr/bin/touch', root + '/go')
                        break
                try:
                    status = process.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                    status = 124
        for filename in ('result.log', 'result.status'):
            try:
                output = rpc('/bin/cat', root + '/' + filename)
            except RuntimeError:
                continue
            (report / filename).write_bytes(output)
        if mount_namespaces:
            (report / 'mount-errors.log').write_bytes(rpc('/usr/sbin/sysctl', '-n', 'kern.rdxnu_mount_errors'))
        print('Evidence:', report, flush=True)
        result = report / 'result.status'
        if rpc('/usr/sbin/sysctl', '-n', 'kern.rdxnu_linux_domains_live').strip() != b'0':
            print('The diagnostic left an active Linux domain.', flush=True)
            return status or 1
        return status or (int(result.read_text()) if result.exists() else 1)
    finally:
        for key, value in previous.items():
            rpc('/usr/sbin/sysctl', key + '=' + value)
        for remote in reversed(installed):
            rpc('/bin/rm', '-rf' if remote == root else '-f', remote)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', required=True, type=lambda value: str(uuid.UUID(value)).upper())
    parser.add_argument('--mount-namespaces', action='store_true')
    parser.add_argument('script', type=Path, help='local executable fixture with a Linux shebang')
    args = parser.parse_args()
    if not args.script.is_file():
        parser.error('a local script file is required')
    with volume_lock():
        raise SystemExit(qualify(args.script, args.kernel, args.mount_namespaces))


if __name__ == '__main__':
    main()
