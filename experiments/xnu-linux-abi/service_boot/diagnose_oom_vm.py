#!/usr/bin/env python3
"""Verify Linux procfs behavior and Darwin's effective memory-pressure bands."""
import json
import os
import re
import subprocess
import sys
import time

from prepare_oom import ABI, MARKER, OUT, digest

sys.path[:0] = [str(ABI), str(ABI / 'installer')]
from audit_personality import audit
from start_vm_tty import deploy
from vm_volume import ensure_root_idle, rpc, volume_lock

KEYS = ('linux_domains_live', 'memfd_live', 'socket_live', 'abstract_live',
        'linux_mm_live', 'linux_vfork_live', 'pidfd_live', 'fscontexts_live',
        'detached_mounts', 'mount_cleanup_pending', 'owned_mounts_live',
        'mountinfo_live')
SAMPLE = re.compile(r'^OOM_NATIVE_BAND pid=(\d+) protected=([01])$', re.M)


def main():
    uuid = rpc('/usr/sbin/sysctl', '-n', 'kern.uuid').decode().strip()
    candidates = [
        path.parent for path in (ABI / 'out/vmapple').glob('*mounts/collection-result.json')
        if json.loads(path.read_text())['kernel_uuid'] == uuid
    ]
    if len(candidates) != 1:
        raise ValueError('expected one build matching the running kernel')
    sources = audit(candidates[0])
    fixture = json.loads((OUT / 'verification.json').read_text())
    if not fixture['linux_reference_pass']:
        raise ValueError('Linux reference must pass first')
    for name, expected in fixture['files'].items():
        if digest(ABI / name) != expected:
            raise ValueError('fixture file changed: ' + name)

    log = OUT / 'vm.log'
    remote = '/Library/RDXNU-P0/oom-'
    env = dict(os.environ, TART_HOME=str(ABI / 'out/vm'))
    tart = ABI / 'out/vm-tools/tart.app/Contents/MacOS/tart'
    samples = []
    errors = []
    with volume_lock():
        ensure_root_idle()
        for name in ('run', 'probe', 'band'):
            deploy(OUT / name, remote + name)
            rpc('/bin/chmod', '755', remote + name)
        with log.open('wb') as output:
            with subprocess.Popen([tart, 'exec', 'rdxnu-25f80', remote + 'run',
                                   remote + 'probe'], env=env, stdout=output,
                                  stderr=subprocess.STDOUT) as job:
                deadline = time.monotonic() + 25
                seen = set()
                while job.poll() is None and time.monotonic() < deadline:
                    for pid, protected in SAMPLE.findall(log.read_text(errors='replace')):
                        if pid in seen:
                            continue
                        seen.add(pid)
                        try:
                            band = int(rpc(remote + 'band', str(int(pid))))
                        except (RuntimeError, ValueError) as error:
                            errors.append(str(error))
                            continue
                        samples.append({'native_pid': int(pid), 'protected': bool(int(protected)),
                                        'effective_band': band})
                    time.sleep(.05)
                if job.poll() is None:
                    job.kill()
                status = job.wait()
        counts = {key: int(rpc('/usr/sbin/sysctl', '-n', 'kern.rdxnu_' + key))
                  for key in KEYS}
    passed = (status == 0 and log.read_text().count(MARKER) == 1
              and [(item['protected'], item['effective_band']) for item in samples]
              == [(True, 189), (False, 142)] and not errors and not any(counts.values()))
    report = dict(kernel_uuid=uuid, source_audit=sources, fixture=fixture, status=status,
                  native_bands=samples, sample_errors=errors, cleanup_counts=counts,
                  log_sha256=digest(log), native_oom_policy_pass=passed,
                  pressure_eviction_order_tested=False, full_init_boot_pass=False)
    rendered = json.dumps(report, indent=2) + '\n'
    (OUT / 'runtime-verification.json').write_text(rendered)
    print(rendered, end='')
    print(log.read_text(), end='')
    if not passed:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
