#!/usr/bin/env python3
"""Trace the packaged Arch system-bus launcher in a disposable Linux container."""
import argparse
import os
from pathlib import Path
import re
import signal
import socket
import subprocess
import time

OUT = Path(__file__).resolve().parent.parent / 'out/service-boot'
PASS = 'ORIGINAL_ARCH_DBUS_LAUNCHER_BUSCTL_PASS'


def run_launcher():
    if not Path('/.dockerenv').is_file() or not os.path.ismount('/run'):
        raise RuntimeError('requires the fixture container with a private /run mount')
    bus_path = '/run/dbus/system_bus_socket'
    journal_path = '/run/systemd/journal/socket'
    Path(bus_path).parent.mkdir(parents=True, exist_ok=True)
    Path(journal_path).parent.mkdir(parents=True, exist_ok=True)
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener, \
            socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as journal:
        listener.bind(bus_path)
        os.chmod(bus_path, 0o666)
        listener.listen()
        journal.bind(journal_path)
        os.chmod(journal_path, 0o666)
        pid = os.fork()
        if pid == 0:
            os.dup2(listener.fileno(), 3, inheritable=True)
            os.set_inheritable(3, True)
            os.environ.update(LISTEN_FDS='1', LISTEN_PID=str(os.getpid()))
            os.execv('/usr/bin/dbus-broker-launch',
                     ['dbus-broker-launch', '--scope', 'system', '--audit'])
        reaped = False
        try:
            for _ in range(25):
                result = subprocess.run(['/usr/bin/busctl', '--system', '--no-pager',
                                         '--timeout=0.2s', 'list'],
                                        capture_output=True, text=True, timeout=1)
                if result.returncode == 0 and 'org.freedesktop.DBus' in result.stdout:
                    print(result.stdout, end='')
                    print(PASS, flush=True)
                    return
                reaped = os.waitpid(pid, os.WNOHANG)[0] == pid
                if reaped:
                    raise RuntimeError('launcher exited: ' + result.stderr)
                time.sleep(0.1)
            raise RuntimeError('system bus did not answer: ' + result.stderr)
        finally:
            if not reaped:
                try:
                    os.kill(pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                os.waitpid(pid, 0)


def check_transition(trace, audit):
    broker = re.search(r'^\[pid\s+(\d+)\]\s+execve\("/usr/bin/dbus-broker",', trace, re.MULTILINE)
    if not broker:
        return False
    calls = re.findall(r'^\[pid\s+' + broker[1] + r'\]\s+(.*)$', trace, re.MULTILINE)
    working = '1<<CAP_SETGID|1<<CAP_SETUID'
    retained = '1<<CAP_AUDIT_WRITE' if audit else '0'
    if audit:
        working += '|1<<CAP_AUDIT_WRITE'
    expected = [
        r'capget\(\{version=0 .*NULL\)\s+= 0',
        r'prctl\(PR_SET_KEEPCAPS, 1\)\s+= 0',
        r'capset\(.*effective=' + re.escape(working) + r', permitted=' + re.escape(working) +
        r', inheritable=' + re.escape(retained) + r'\}\) = 0',
        r'setresgid\(81, 81, 81\)\s+= 0',
        r'setgroups\(0, NULL\)\s+= 0',
        r'setresuid\(81, 81, 81\)\s+= 0',
        r'prctl\(PR_SET_KEEPCAPS, 0\)\s+= 0',
        r'capset\(.*effective=' + re.escape(retained) + r', permitted=' + re.escape(retained) +
        r', inheritable=' + re.escape(retained) + r'\}\) = 0',
    ]
    if audit:
        expected.append(r'prctl\(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, CAP_AUDIT_WRITE, 0, 0\)\s+= 0')
    expected.extend([
        r'execve\("/usr/bin/dbus-broker",.*\) = 0',
        r'capget\(.*effective=' + re.escape(retained) + r', permitted=' + re.escape(retained) +
        r', inheritable=' + re.escape(retained) + r'\}\) = 0',
    ])
    remaining = iter(calls)
    return all(any(re.match(pattern, call) for call in remaining) for pattern in expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', default='rdxnu-reactor-trace:local',
                        help='Arch Linux ARM container image with Python and strace')
    parser.add_argument('--guest', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.guest:
        run_launcher()
        return
    image = subprocess.check_output(['docker', 'image', 'inspect', args.image,
                                     '--format', '{{.Id}}'], text=True).strip()
    base = ['docker', 'run', '--rm', '--network', 'none', '--tmpfs', '/run']
    OUT.mkdir(parents=True, exist_ok=True)
    identity = subprocess.check_output([*base, image, 'sh', '-ec',
                                        'uname -r; pacman -Q dbus-broker libcap-ng systemd strace; '
                                        'sha256sum /usr/bin/dbus-broker-launch /usr/lib/libcap-ng.so.0'],
                                       text=True, timeout=20)
    (OUT / 'launcher-reference-identity.txt').write_text(image + '\n' + identity)
    source = Path(__file__).resolve()
    for name, extra in [('without-audit', ['--cap-drop', 'AUDIT_WRITE']), ('with-audit', [])]:
        result = subprocess.run([*base, '--cap-add', 'SYS_PTRACE', *extra,
                                 '--volume', f'{source}:/trace_launcher.py:ro', image,
                                 'timeout', '15s', 'strace', '-f', '-qq',
                                 '-e', 'trace=capget,capset,prctl,setgroups,setgid,setuid,setresgid,setresuid,execve',
                                 'python3', '/trace_launcher.py', '--guest'],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=20)
        log = OUT / f'launcher-reference-{name}.log'
        log.write_text(result.stdout)
        if result.returncode or PASS not in result.stdout or not check_transition(result.stdout, name == 'with-audit'):
            raise RuntimeError(f'launcher reference failed; evidence at {log}')
        print(log)


if __name__ == '__main__':
    main()
