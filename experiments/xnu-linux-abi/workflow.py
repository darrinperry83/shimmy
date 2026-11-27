#!/usr/bin/env python3
"""Build, verify, or preserve the current VM personality without installing it."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
OUT = HERE / 'out'
FLAGS = ['--no-lto', '--no-bti', '--with-linux-mounts']


def read(path):
    return json.loads(path.read_text())


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def verify():
    runtime = read(HERE / 'mounts/evidence.json')
    terminal = read(HERE / 'terminal/evidence.json')
    audit = read(OUT / 'mounts/source-audit.json')
    uuid = runtime['kernel_uuid']
    saved = OUT / 'checkpoints' / uuid.lower()
    if audit['kernel_uuid'] != uuid and saved.exists():
        audit = read(saved / 'source-audit.json')
    if terminal['kernel_uuid'] != uuid or audit['kernel_uuid'] != uuid:
        raise ValueError('kernel evidence identities differ')
    if not audit['all_compiled_overlays_match'] or not audit['source_restored']:
        raise ValueError('compiled source audit did not pass')
    if not runtime['device_mount_core_runtime_pass'] or not runtime['devpts_tty_core_runtime_pass']:
        raise ValueError('device/PTY runtime gates did not pass')
    if not terminal['scripted_arch_pty']['native_arch_pty_shell_core_pass']:
        raise ValueError('original Arch scripted PTY gate did not pass')
    live = terminal['live_console']
    for key in ('typed_keyboard_input_pass', 'console_stop_cleanup_pass', 'console_restart_typed_pass'):
        if not live[key]:
            raise ValueError('missing live console gate: ' + key)
    for entry in runtime['proof_logs'].values():
        if digest(HERE / entry['path']) != entry['sha256']:
            raise ValueError('runtime proof changed: ' + entry['path'])
    for key in ('typed_proof_log', 'stop_log', 'restart_log'):
        if digest(HERE / live[key]) != live[key + '_sha256']:
            raise ValueError('console proof changed: ' + live[key])
    candidates = []
    for report in (OUT / 'vmapple').glob('*mounts/collection-result.json'):
        candidate = read(report)
        if candidate['kernel_uuid'] == uuid and candidate['sha256'] == runtime['collection_sha256']:
            candidates.append((report, candidate))
    if not candidates and saved.exists():
        candidates.append((saved / 'checkpoint.json', dict(kernel_uuid=uuid, collection=str(saved / 'boot.kc'))))
    if len(candidates) != 1:
        raise ValueError('expected exactly one matching kernel collection')
    report, candidate = candidates[0]
    collection = Path(candidate['collection'])
    if digest(collection) != runtime['collection_sha256']:
        raise ValueError('kernel collection changed')
    return dict(kernel_uuid=uuid, collection_sha256=digest(collection),
                collection=str(collection), collection_report=str(report),
                dependencies=read(HERE / 'dependencies.json'),
                full_init_boot_pass=False, physical_hardware_qualified=False)


def preserve(report):
    target = OUT / 'checkpoints' / report['kernel_uuid'].lower()
    if target.exists():
        saved = read(target / 'checkpoint.json')
        if saved['collection_sha256'] != report['collection_sha256']:
            raise ValueError('checkpoint UUID collision')
        if digest(target / 'boot.kc') != saved['collection_sha256']:
            raise ValueError('preserved collection changed')
        return target
    target.mkdir(parents=True)
    try:
        shutil.copy2(report['collection'], target / 'boot.kc')
        for source, name in [(HERE / 'dependencies.json', 'dependencies.json'),
                             (HERE / 'mounts/evidence.json', 'mounts-evidence.json'),
                             (HERE / 'terminal/evidence.json', 'terminal-evidence.json'),
                             (OUT / 'mounts/source-audit.json', 'source-audit.json')]:
            shutil.copy2(source, target / name)
        if digest(target / 'boot.kc') != report['collection_sha256']:
            raise ValueError('checkpoint copy failed verification')
        report = dict(report, repository_commit=subprocess.check_output(
            ['git', '-C', str(HERE), 'rev-parse', 'HEAD'], text=True).strip())
        (target / 'checkpoint.json').write_text(json.dumps(report, indent=2) + '\n')
    except BaseException:
        shutil.rmtree(target)
        raise
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('verify', 'checkpoint', 'build'))
    args = parser.parse_args()
    report = verify()
    if args.action in ('checkpoint', 'build'):
        report['preserved_checkpoint'] = str(preserve(report))
    print(json.dumps(report, indent=2), flush=True)
    if args.action == 'build':
        # Keep reference fixture hashes and the passing collection intact until
        # the checkpoint above has been verified. No staging/boot side effects.
        for name in ('build_vm_baseline.py', 'link_vm_baseline.py'):
            subprocess.run([sys.executable, str(HERE / name), *FLAGS], check=True)


if __name__ == '__main__':
    main()
