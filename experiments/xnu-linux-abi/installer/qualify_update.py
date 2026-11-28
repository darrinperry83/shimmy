#!/usr/bin/env python3
"""Qualify an Arch installer update under Linux while preserving the selection."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import uuid

from prepare import BASE, HERE, OUT, run


def packages(manifest):
    return dict(line.split(maxsplit=1) for line in
                manifest.with_name('packages.txt').read_text().splitlines())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--updated-container', help='Reuse a successful stopped package update container')
    source.add_argument('--refresh', action='store_true', help='Run a full pacman update in a fresh disposable container')
    args = parser.parse_args()
    selection = OUT / 'latest.json'
    before = selection.read_bytes()
    current = HERE.parent / json.loads(before)['manifest']
    container = args.updated_container or 'rdxnu-arch-update-' + uuid.uuid4().hex[:12]
    try:
        if args.refresh:
            updated = subprocess.run(
                ['docker', 'run', '--name', container, '--network', 'bridge', BASE,
                 'pacman', '--disable-sandbox', '-Syu', '--needed', '--noconfirm', 'arch-install-scripts'],
                timeout=900,
            )
            updated.check_returncode()
        candidate = json.loads(run([sys.executable, HERE / 'prepare.py',
                                    '--updated-container', container, '--isolated'], timeout=420))
    finally:
        if args.refresh:
            subprocess.run(['docker', 'rm', '-f', container], capture_output=True, timeout=30)
    manifest = HERE.parent / candidate['manifest']
    reference = json.loads(run([sys.executable, HERE / 'reference.py', '--manifest', manifest], timeout=420))
    if not reference['linux_full_init_reference_pass'] or reference['installer_archive_sha256'] != candidate['archive_sha256']:
        raise RuntimeError('Linux proof does not match the captured candidate')
    if selection.read_bytes() != before:
        raise RuntimeError('installer selection changed while the candidate was being tested')
    prior, updated = packages(current), packages(manifest)
    changes = {
        name: dict(before=prior.get(name), after=updated.get(name))
        for name in sorted(prior.keys() | updated.keys()) if prior.get(name) != updated.get(name)
    }
    result = dict(selected_manifest=str(current.relative_to(HERE.parent)), candidate_manifest=candidate['manifest'],
                  candidate_archive_sha256=candidate['archive_sha256'], package_changes=changes,
                  linux_full_init_reference_pass=True, xnu_full_init_boot_pass=False)
    output = json.dumps(result, indent=2) + '\n'
    manifest.with_name('update-qualification.json').write_text(output)
    print(output, end='')


if __name__ == '__main__':
    main()
