#!/usr/bin/env python3
"""Record a local before/after panic-report comparison for one XNU control boot.

This reads macOS diagnostic reports and writes only beneath the ignored local
out/physical-handoff directory. It does not touch boot policy or volumes.
"""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent
sys.path.insert(0, str(PROJECT / 'installer'))
import collect_physical_attempt as collector

BASELINE = PROJECT / 'out/physical-handoff/stock-xnu-control/evidence-before.json'
MODEL = 'Mac14,5'
BUILD = '25F80'
STOCK_KERNEL_UUID = '24CFFB64-4032-38AF-AD6A-48C74B5137BD'


def command(*args):
    return subprocess.check_output(args, text=True).strip()


def host():
    result = {
        'model': command('/usr/sbin/sysctl', '-n', 'hw.model'),
        'build': command('/usr/bin/sw_vers', '-buildVersion'),
        'running_kernel_uuid': command('/usr/sbin/sysctl', '-n', 'kern.uuid'),
    }
    if result != {'model': MODEL, 'build': BUILD,
                  'running_kernel_uuid': STOCK_KERNEL_UUID}:
        raise ValueError('host model, build, or running stock kernel changed')
    return result


def reports(since_ns=None):
    return collector.panic_reports(time.time_ns(), since_ns)


def report_key(item):
    return (item['path'], item['mtime_ns'], item['size'])


def before():
    identity = host()
    captured = time.time_ns()
    snapshot = {
        'schema': 1,
        'control': 'stock-25F80-Mac14,5-XNU',
        'host': identity,
        'captured_at_ns': captured,
        'panic_reports': reports(),
    }
    BASELINE.parent.mkdir(parents=True, exist_ok=True)
    if BASELINE.is_symlink():
        raise ValueError('baseline path is a symlink')
    with BASELINE.open('x') as stream:
        json.dump(snapshot, stream, indent=2)
        stream.write('\n')
        stream.flush()
    print(json.dumps({'baseline': str(BASELINE), 'captured_at_ns': captured,
                      'known_panic_reports': len(snapshot['panic_reports'])}, indent=2))


def after():
    if BASELINE.is_symlink() or not BASELINE.is_file():
        raise ValueError('stock XNU control baseline is missing or unsafe')
    old = json.loads(BASELINE.read_text())
    if (old.get('schema') != 1 or old.get('control') != 'stock-25F80-Mac14,5-XNU'
            or old.get('host') != host()):
        raise ValueError('baseline does not match this host and stock kernel')
    current = reports(old['captured_at_ns'])
    known = {report_key(item) for item in old['panic_reports']}
    fresh = [item for item in current
             if report_key(item) not in known and
             item['mtime_ns'] > old['captured_at_ns']]
    print(json.dumps({
        'baseline': str(BASELINE),
        'new_panic_reports': fresh,
        'new_panic_report_count': len(fresh),
        'interpretation': ('A matching Process 1 exec panic is positive evidence of '
                           'XNU root mount and userspace startup. No new panic report '
                           'does not prove XNU never received control.'),
    }, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--before', action='store_true')
    mode.add_argument('--after', action='store_true')
    args = parser.parse_args()
    try:
        before() if args.before else after()
    except (OSError, ValueError, KeyError, TypeError, json.JSONDecodeError,
            subprocess.CalledProcessError) as error:
        parser.exit(1, f'XNU control evidence refused: {error}\n')


if __name__ == '__main__':
    main()
