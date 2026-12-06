#!/usr/bin/env python3
"""Collect read-only evidence before or after a controlled RDXNU physical boot.

The only write is an explicit, exclusive local --baseline snapshot. This tool
never mounts a volume, requests administrator access, or changes boot policy.
An absent Arch status file cannot distinguish an early boot failure from a
kernel that never received control: native init writes it only after APFS mount.
"""

import argparse
from datetime import datetime, timezone
import errno
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import time

sys.dont_write_bytecode = True
import physical_volume as volume
import prepare_physical_boot as boot
import prepare_physical_root as arch_root
import stage_physical_recovery_payload as stage


BASELINE = volume.OUT / 'physical-attempt-baseline.json'
STATUS = volume.HOST_MOUNT / '.rdxnu-boot-status'
PANIC_DIRECTORY = Path('/Library/Logs/DiagnosticReports')
PANIC_AGE_NS = 14 * 24 * 60 * 60 * 1_000_000_000
PANIC_NAMES = re.compile(r'(?i)^(?:panic|kernel)[^/]*\.(?:panic|ips)$')
MAX_PANICS = 40
MAX_PANIC_READ = 256 * 1024
RECOVERY_REPORT_NAME = re.compile(
    r'\.rdxnu-recovery-check\.(?P<stamp>[0-9]{8}T[0-9]{6}Z|unavailable)\.(?P<pid>[0-9]{1,10})\Z')
MAX_RECOVERY_REPORT_READ = 256
RECOVERY_REPORT_BODY = re.compile(
    r'captured_utc=(?P<stamp>[0-9]{8}T[0-9]{6}Z|unavailable)\n'
    r'pairing=(?P<pairing>yes|no)\n'
    r'sip_fs_bit_0x2=(?P<sip>yes|no)\n'
    r'staged_inspect=(?P<inspect>pass|fail)\n'
    r'(?:(?:cache_restricted=(?P<cache>yes|no)\n'
    r'access_gate=(?P<access>yes|no)\n))?'
    r'arch_candidate_installed_by_go=no\n\Z')


def sha256(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def utc(ns):
    return datetime.fromtimestamp(ns / 1_000_000_000, timezone.utc).isoformat()


def safe_regular(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode):
        raise ValueError(f'expected a real regular file: {path}')
    return info


def target_identity():
    """Fail closed before reading any RDXNU volume, using pinned UUID checks."""
    current = volume.container()
    system = volume.expected_volume(boot.runtime.STUB, volume.TEST_SYSTEM,
                                    volume.TEST_GROUP)
    data = volume.expected_volume(boot.DATA, volume.TEST_GROUP,
                                  volume.TEST_GROUP)
    if (system.get('APFSContainerReference') != current['ContainerReference'] or
            data.get('APFSContainerReference') != current['ContainerReference']):
        raise ValueError('RDXNU-Test mount is outside the pinned APFS container')
    if volume.MANIFEST.is_symlink() or not volume.MANIFEST.is_file():
        raise ValueError('recorded Arch volume manifest is missing or unsafe')
    record = json.loads(volume.MANIFEST.read_text())
    arch = volume.verify(record, current)
    return {
        'model': volume.MODEL, 'build': volume.BUILD,
        'container_uuid': volume.CONTAINER_UUID,
        'primary_group_uuid': volume.PRIMARY_GROUP,
        'test_group_uuid': volume.TEST_GROUP,
        'test_system_uuid': volume.TEST_SYSTEM,
        'test_system_mount': str(boot.runtime.STUB),
        'test_system_read_only': system.get('WritableVolume') is False,
        'test_data_mount': str(boot.DATA),
        'test_data_uuid': data['VolumeUUID'],
        'arch_root_mount': str(volume.HOST_MOUNT),
        'arch_root_uuid': record['volume_uuid'],
        'arch_root_device': arch['DeviceIdentifier'],
        'exact_volume_identity_verified': True,
    }


def candidate_identity(candidate):
    path = Path(candidate).absolute()
    if path.is_symlink() or not path.is_dir():
        raise ValueError('candidate directory is missing or a symlink')
    manifest_path = path / 'manifest.json'
    safe_regular(manifest_path)
    manifest = json.loads(manifest_path.read_text())
    if (manifest.get('model') != volume.MODEL or
            manifest.get('build') != volume.BUILD or
            manifest.get('board') != 'j414cap' or
            not re.fullmatch(r'[0-9A-F-]{36}', manifest.get('kernel_uuid', '')) or
            not re.fullmatch(r'[0-9a-f]{64}', manifest.get('collection_sha256', '')) or
            not re.fullmatch(r'[0-9a-f]{64}', manifest.get('native_init_sha256', ''))):
        raise ValueError('candidate manifest does not match the pinned physical target')
    return {
        'path': str(path),
        'manifest_sha256': sha256(manifest_path),
        'kernel_uuid': manifest['kernel_uuid'],
        'collection_sha256': manifest['collection_sha256'],
        'native_init_sha256': manifest['native_init_sha256'],
    }


def root_state():
    try:
        result = arch_root.inspect()
        return {'verified': result.get('verified') is True,
                'volume_uuid': result.get('volume_uuid'),
                'handoff_sha256': result.get('handoff_sha256'),
                'package_database_count': result.get('package_database_count')}
    except (OSError, ValueError, KeyError, TypeError, json.JSONDecodeError,
            subprocess.CalledProcessError) as error:
        return {'verified': False, 'error': str(error)}


def status_state():
    try:
        info = safe_regular(STATUS)
    except FileNotFoundError:
        return {'state': 'missing'}
    except (OSError, ValueError) as error:
        return {'state': 'unavailable', 'error': str(error)}
    metadata = {'regular_file_verified': True, 'owner_uid': info.st_uid,
                'mode': oct(stat.S_IMODE(info.st_mode)),
                'mtime_ns': info.st_mtime_ns, 'mtime_utc': utc(info.st_mtime_ns),
                'size': info.st_size}
    if info.st_size > 4096:
        return dict(metadata, state='unavailable',
                    error='status file exceeds 4096 bytes')
    try:
        content = STATUS.read_bytes()
        value = content.decode('utf-8').strip()
    except PermissionError as error:
        if error.errno == errno.EACCES:
            return dict(metadata, state='unreadable_requires_root',
                        error='status content requires root')
        return dict(metadata, state='unavailable', error=str(error))
    except (OSError, UnicodeError) as error:
        return dict(metadata, state='unavailable', error=str(error))
    return dict(metadata, state='present', value=value,
                sha256=hashlib.sha256(content).hexdigest())


def payload_at(path, candidate):
    """Hash one staged payload independently against its frozen local receipt."""
    result = {'directory': str(path), 'verified': False, 'files': {}}
    try:
        if path.is_symlink() or not path.is_dir():
            raise ValueError('payload directory is missing or unsafe')
        directory_info = path.stat()
        if (directory_info.st_uid != 0 or
                stat.S_IMODE(directory_info.st_mode) != 0o755):
            raise ValueError('payload directory owner or mode changed')
        if {entry.name for entry in path.iterdir()} != set(stage.FILES):
            raise ValueError('payload file set changed')
        receipt_path = path / 'payload-receipt.json'
        receipt_info = safe_regular(receipt_path)
        if (receipt_info.st_uid != 0 or
                stat.S_IMODE(receipt_info.st_mode) != stage.FILES['payload-receipt.json']):
            raise ValueError('payload receipt owner or mode changed')
        receipt = json.loads(receipt_path.read_text())
        result['receipt_sha256'] = sha256(receipt_path)
        result['receipt'] = {key: receipt.get(key) for key in (
            'schema', 'state', 'kernel_uuid', 'collection_sha256',
            'native_init_sha256', 'target_system_uuid', 'target_group_uuid',
            'data_volume_uuid', 'container_uuid',
            'runtime_stage_receipt_sha256', 'root_handoff_receipt_sha256')}
        if (receipt.get('schema') != 1 or
                receipt.get('state') != 'staged-for-controlled-attempt' or
                receipt.get('kernel_uuid') != candidate['kernel_uuid'] or
                receipt.get('collection_sha256') != candidate['collection_sha256'] or
                receipt.get('native_init_sha256') != candidate['native_init_sha256'] or
                receipt.get('target_system_uuid') != volume.TEST_SYSTEM or
                receipt.get('target_group_uuid') != volume.TEST_GROUP or
                receipt.get('data_volume_uuid') != volume.TEST_GROUP or
                receipt.get('container_uuid') != volume.CONTAINER_UUID or
                receipt.get('bootable') is not False):
            raise ValueError('payload receipt does not match the pinned target and candidate')
        if set(receipt.get('files', {})) != set(stage.FILES) - {'payload-receipt.json'}:
            raise ValueError('payload receipt file set changed')
        if sha256(boot.STAGE_RECEIPT) != receipt['runtime_stage_receipt_sha256']:
            raise ValueError('runtime stage receipt changed')
        if sha256(arch_root.HANDOFF_RECEIPT) != receipt['root_handoff_receipt_sha256']:
            raise ValueError('root handoff receipt changed')
        for name, expected in receipt['files'].items():
            file = path / name
            info = safe_regular(file)
            actual = sha256(file)
            matching = (info.st_uid == 0 and stat.S_IMODE(info.st_mode) == stage.FILES[name]
                        and expected['mode'] == oct(stage.FILES[name])
                        and info.st_size == expected['size'] and actual == expected['sha256'])
            result['files'][name] = {'sha256': actual, 'size': info.st_size,
                                     'receipt_sha256': expected['sha256'],
                                     'matches_receipt': matching}
            if not matching:
                raise ValueError(f'staged payload hash or metadata changed: {name}')
        if (result['files']['kernel.development.t6020.kc']['sha256'] !=
                candidate['collection_sha256'] or
                result['files']['manifest.json']['sha256'] != candidate['manifest_sha256']):
            raise ValueError('staged collection or manifest differs from candidate')
        result['verified'] = True
    except (OSError, ValueError, KeyError, TypeError, json.JSONDecodeError) as error:
        result['error'] = str(error)
    return result


def payload_state(candidate):
    """Prefer the verified source revision, retaining the older baseline payload."""
    legacy = boot.DATA / stage.payload_name(candidate['kernel_uuid'])
    try:
        bundle = Path(candidate['path'])
        manifest_path = bundle / 'manifest.json'
        safe_regular(manifest_path)
        manifest = json.loads(manifest_path.read_text())
        plan = boot.recovery_plan(bundle, manifest)
        revision = Path(plan['revision_payload_directory'])
        expected = stage.payload_name(candidate['kernel_uuid'],
                                      plan['recovery_helper_sha256'])
        if revision.parent != boot.DATA or revision.name != expected:
            raise ValueError('Recovery revision plan is outside the exact test Data root')
        if revision.exists() or revision.is_symlink():
            return payload_at(revision, candidate)
    except (OSError, ValueError, KeyError, TypeError, json.JSONDecodeError) as error:
        return {'directory': str(legacy), 'verified': False, 'files': {},
                'error': f'Recovery revision plan did not verify: {error}'}
    return payload_at(legacy, candidate)


def policy_state():
    if os.geteuid() != 0:
        return {'state': 'unavailable_requires_root',
                'detail': 'bputil display requires root; no administrator prompt was requested'}
    try:
        process = subprocess.run(['/usr/bin/bputil', '-d', '-v', volume.TEST_GROUP],
                                 capture_output=True, text=True, timeout=15, check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        return {'state': 'unavailable', 'error': str(error)}
    if process.returncode:
        return {'state': 'unavailable', 'exit_code': process.returncode,
                'error': process.stderr.strip()[:1024]}
    output = process.stdout[:65536]
    return {'state': 'readable', 'display': output,
            'display_sha256': hashlib.sha256(output.encode()).hexdigest(),
            'truncated': len(process.stdout) > 65536}


def recovery_check_state(data):
    """Read only the newest generated go report on the verified test Data mount.

    Call this only after target_identity() has checked that mount's APFS UUID.
    No report grants permission to configure a boot object.
    """
    try:
        if data.is_symlink() or not data.is_dir():
            raise ValueError('test Data report directory is unsafe')
        entries = []
        for path in data.iterdir():
            match = RECOVERY_REPORT_NAME.fullmatch(path.name)
            if match:
                info = path.lstat()
                entries.append((info.st_mtime_ns, path.name, path, info, match['stamp']))
        if not entries:
            return {'state': 'missing'}
        _, _, path, info, stamp = max(entries)
        result = {'path': str(path), 'mtime_ns': info.st_mtime_ns,
                  'mtime_utc': utc(info.st_mtime_ns)}
        if (not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or
                info.st_uid != 0 or stat.S_IMODE(info.st_mode) != 0o644 or
                not 0 < info.st_size <= MAX_RECOVERY_REPORT_READ):
            raise ValueError('latest Recovery report has unsafe type, owner, mode, or size')
        descriptor = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        try:
            opened = os.fstat(descriptor)
            if ((opened.st_dev, opened.st_ino, opened.st_size) !=
                    (info.st_dev, info.st_ino, info.st_size) or
                    not stat.S_ISREG(opened.st_mode)):
                raise ValueError('latest Recovery report changed while opening')
            content = os.read(descriptor, MAX_RECOVERY_REPORT_READ + 1)
        finally:
            os.close(descriptor)
        if len(content) != info.st_size or len(content) > MAX_RECOVERY_REPORT_READ:
            raise ValueError('latest Recovery report changed while reading')
        body = RECOVERY_REPORT_BODY.fullmatch(content.decode('ascii'))
        if body is None or body['stamp'] != stamp:
            raise ValueError('latest Recovery report format or time changed')
        if stamp != 'unavailable':
            datetime.strptime(stamp, '%Y%m%dT%H%M%SZ')
        report = dict(result, state='verified', captured_utc=stamp,
                      pairing=body['pairing'], sip_fs_bit_0x2=body['sip'],
                      staged_inspect=body['inspect'],
                      arch_candidate_installed_by_go=False,
                      sha256=hashlib.sha256(content).hexdigest())
        if body['cache'] is not None:
            if (body['access'] == 'yes') != (body['sip'] == 'yes' or body['cache'] == 'yes'):
                raise ValueError('Recovery report access gate is inconsistent')
            report['cache_restricted'] = body['cache']
            report['access_gate'] = body['access']
        return report
    except (OSError, ValueError, UnicodeError) as error:
        return {'state': 'unavailable', 'error': str(error)}


def panic_summary(path):
    try:
        with path.open('rb') as stream:
            text = stream.read(MAX_PANIC_READ).decode('utf-8', errors='replace')
    except OSError:
        return None
    match = re.search(r'(?im)^\s*(panic\(cpu[^\n]*|panicString[^\n]*)', text)
    if match:
        return match.group(1)[:1024]
    return None


def panic_reports(now_ns, summary_since_ns=None):
    """Inspect only panic-named system reports; never scan unrelated diagnostics."""
    if not PANIC_DIRECTORY.is_dir():
        return []
    found = []
    for path in PANIC_DIRECTORY.iterdir():
        if not PANIC_NAMES.fullmatch(path.name):
            continue
        try:
            info = safe_regular(path)
        except (OSError, ValueError):
            continue
        if info.st_mtime_ns < now_ns - PANIC_AGE_NS:
            continue
        item = {'path': str(path), 'mtime_ns': info.st_mtime_ns,
                'mtime_utc': utc(info.st_mtime_ns), 'size': info.st_size}
        if summary_since_ns is not None and info.st_mtime_ns > summary_since_ns:
            item['summary'] = panic_summary(path)
        found.append(item)
    return sorted(found, key=lambda item: item['mtime_ns'], reverse=True)[:MAX_PANICS]


def collect(candidate_path, *, baseline=None):
    now_ns = time.time_ns()
    target = target_identity()
    candidate = candidate_identity(candidate_path)
    root = root_state()
    payload = payload_state(candidate)
    snapshot = {
        'schema': 1, 'captured_at_ns': now_ns, 'captured_at_utc': utc(now_ns),
        'target': target, 'candidate': candidate,
        'arch_root': root, 'payload': payload,
        'boot_status': status_state(), 'boot_policy': policy_state(),
        'recovery_check': recovery_check_state(boot.DATA),
        'panic_reports': panic_reports(now_ns,
                                       baseline['captured_at_ns'] if baseline else None),
    }
    if baseline is not None:
        snapshot['comparison'] = compare(baseline, snapshot)
    return snapshot


def compare(baseline, current):
    if baseline.get('schema') != 1:
        raise ValueError('unsupported physical attempt baseline schema')
    immutable_target = ('model', 'build', 'container_uuid', 'primary_group_uuid',
                        'test_group_uuid', 'test_system_uuid', 'test_data_uuid',
                        'arch_root_uuid')
    if (any(baseline.get('target', {}).get(key) != current['target'].get(key)
            for key in immutable_target) or
            baseline.get('candidate') != current['candidate']):
        raise ValueError('baseline targets a different Mac, volume, or candidate')
    old = baseline['boot_status']
    new = current['boot_status']
    fresh_metadata = (new['state'] in {'present', 'unreadable_requires_root'} and
                      new.get('regular_file_verified') is True and
                      new.get('owner_uid') == 0 and new.get('mode') == '0o600' and
                      new['mtime_ns'] > baseline['captured_at_ns'] and
                      new['mtime_ns'] > old.get('mtime_ns', -1))
    fresh_content = fresh_metadata and new['state'] == 'present'
    old_panics = {(item['path'], item['mtime_ns'], item['size'])
                  for item in baseline.get('panic_reports', [])}
    new_panics = [item for item in current['panic_reports']
                  if (item['path'], item['mtime_ns'], item['size']) not in old_panics
                  and item['mtime_ns'] > baseline['captured_at_ns']]
    old_policy = baseline.get('boot_policy', {})
    policy = current['boot_policy']
    return {
        'status_outcome': (
            'fresh_arch_root_status_observed' if fresh_content else
            'fresh_arch_root_status_metadata_observed' if fresh_metadata else
            'pre_mount_outcome_unknown'),
        'status_changed_since_baseline': fresh_metadata,
        'status_value_readable': fresh_content,
        'status_note': (
            'A fresh file proves native init reached the mounted Arch root; '
            'it does not prove full systemd boot.' if fresh_content else
            'A fresh root-owned mode 0600 status file was observed on the verified '
            'Arch root, but its milestone value requires root to read.' if fresh_metadata else
            'Native init writes this file only after mounting the Arch root; '
            'a missing or stale file does not prove the kernel never ran.'),
        'payload_changed_since_baseline': (
            current['payload'].get('receipt_sha256') !=
            baseline.get('payload', {}).get('receipt_sha256') or
            current['payload'].get('files') != baseline.get('payload', {}).get('files')),
        'root_verification_changed': current['arch_root'] != baseline.get('arch_root'),
        'recovery_check_new_since_baseline': (
            current.get('recovery_check', {}).get('state') == 'verified' and
            current['recovery_check']['mtime_ns'] > baseline['captured_at_ns']),
        'policy_changed_if_readable': (
            policy.get('display_sha256') != old_policy.get('display_sha256')
            if policy.get('state') == old_policy.get('state') == 'readable' else None),
        'new_panic_reports': new_panics,
    }


def write_baseline(snapshot):
    if (not snapshot['target']['test_system_read_only'] or
            not snapshot['arch_root']['verified'] or
            not snapshot['payload']['verified']):
        raise ValueError('baseline requires a read-only test System, verified Arch root, '
                         'and verified staged payload')
    gate = stage.inspect(snapshot['candidate']['path'])
    if (gate['payload_state'] != 'verified' or
            gate['ready_for_controlled_physical_attempt'] is not True):
        raise ValueError('physical boot gate or staged Recovery payload no longer verifies')
    BASELINE.parent.mkdir(parents=True, exist_ok=True)
    if BASELINE.is_symlink():
        raise ValueError('baseline path is a symlink')
    with BASELINE.open('x') as stream:
        json.dump(snapshot, stream, indent=2)
        stream.write('\n')
        stream.flush()
        os.fsync(stream.fileno())


def read_baseline():
    if BASELINE.is_symlink():
        raise ValueError('baseline path is a symlink')
    if not BASELINE.exists():
        return None
    safe_regular(BASELINE)
    return json.loads(BASELINE.read_text())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', type=Path, required=True,
                        help='immutable physical boot candidate directory')
    parser.add_argument('--baseline', action='store_true',
                        help='exclusively save a verified preboot snapshot under out/installer')
    args = parser.parse_args()
    try:
        if args.baseline and read_baseline() is not None:
            raise ValueError(f'baseline already exists: {BASELINE}')
        baseline = None if args.baseline else read_baseline()
        snapshot = collect(args.candidate, baseline=baseline)
        if args.baseline:
            write_baseline(snapshot)
            snapshot['baseline_saved_to'] = str(BASELINE)
        elif baseline is None:
            snapshot['comparison'] = {
                'status_outcome': 'pre_mount_outcome_unknown',
                'status_note': 'No preboot baseline exists; run --baseline before the attempt.',
            }
        print(json.dumps(snapshot, indent=2))
    except (OSError, ValueError, KeyError, TypeError, json.JSONDecodeError,
            subprocess.CalledProcessError) as error:
        parser.exit(1, f'Physical attempt evidence collection failed: {error}\n')


if __name__ == '__main__':
    main()
