#!/usr/bin/env python3
"""Report whether the current XNU overlays compose against an official source tag."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

from audit_personality import overlay_profile
from build_vm_baseline import OUT, elf_svc_source, personality_edits
import prepare

APPLE_XNU = 'https://github.com/apple-oss-distributions/xnu.git'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def audit_source(root, revision, build):
    stages = {}
    try:
        source = (root / prepare.SLEH).read_bytes()
        patched = prepare.compose_svc_probe(source).encode()
        if build['elf_experiment']:
            patched = elf_svc_source(patched)
        stages['svc_entry'] = {'source_sha256': digest(source), 'overlay_sha256': digest(patched)}
    except (AssertionError, OSError, ValueError) as error:
        stages['svc_entry'] = {'error': str(error) or 'SVC patch anchor changed'}
    try:
        edits = personality_edits(root, overlay_profile(build), expected_revision=revision)
        stages['personality'] = {
            str(path.relative_to(root)): dict(source_sha256=digest(before) if before is not None else None,
                                             overlay_sha256=digest(after))
            for path, (before, after) in edits.items()
        }
    except (AssertionError, OSError, subprocess.CalledProcessError, ValueError) as error:
        stages['personality'] = {'error': str(error) or 'overlay patch anchor changed'}
    return stages


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tag', help='An official xnu-N.N.N release tag')
    parser.add_argument('--profile-build', required=True, type=Path,
                        help='Existing build-result.json that specifies the features to audit')
    args = parser.parse_args()
    if not re.fullmatch(r'xnu-[0-9]+(?:\.[0-9]+)+', args.tag):
        parser.error('use an official xnu-N.N.N release tag')
    build = json.loads(args.profile_build.read_text())
    if not build.get('svc_probe_present') or not build.get('linux_mounts_experiment'):
        parser.error('provide a Linux mounts build profile')
    destination = OUT / 'xnu-update-audits'
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=args.tag + '-', dir=destination) as directory:
        root = Path(directory) / 'source'
        subprocess.run(['git', 'clone', '--quiet', '--depth=1', '--branch', args.tag,
                        APPLE_XNU, root], check=True, timeout=180)
        revision = subprocess.check_output(['git', '-C', root, 'rev-parse', 'HEAD'], text=True).strip()
        stages = audit_source(root, revision, build)
        unchanged = not subprocess.check_output(['git', '-C', root, 'status', '--porcelain'], text=True)
    passed = unchanged and all('error' not in stage for stage in stages.values())
    report = dict(source_tag=args.tag, source_commit=revision, profile_build=str(args.profile_build),
                  checkout_unchanged=unchanged, source_overlay_pass=passed,
                  current_pinned_tag=prepare.TAG, current_compile_pin_matches=revision == prepare.COMMIT,
                  kernel_built=False, kernel_booted=False, stages=stages)
    output = json.dumps(report, indent=2) + '\n'
    (destination / (args.tag + '.json')).write_text(output)
    print(output, end='')
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
