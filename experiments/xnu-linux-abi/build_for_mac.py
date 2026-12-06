#!/usr/bin/env python3
"""Plan or compile a pinned RDXNU kernel for the Mac running this command.

The default action reads host and local toolchain state only. --build fetches
the pinned source/KDK if needed, then compiles and audits a kernel. This tool
never links a boot collection, changes boot policy, installs, or reboots.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import uuid
import startup_archive


HERE = Path(__file__).resolve().parent
OUT = HERE / 'out'
DEPENDENCIES = HERE / 'dependencies.json'
BUILD_SCRIPT = HERE / 'build_kernel.py'
PERSONALITY_SCRIPT = HERE / 'build_vm_baseline.py'
SOURCE = OUT / 'xnu'
PINNED_MACHINE_CONFIGS = frozenset({
    'T6000', 'T6020', 'T6030', 'T6031', 'T6041', 'T6050',
    'T8101', 'T8103', 'T8112', 'T8122', 'T8132', 'T8142',
})


def command(*args):
    return subprocess.check_output(args, text=True).strip()


def plist_command(*args):
    return plistlib.loads(subprocess.check_output(args))


def nul_strings(value):
    if isinstance(value, bytes):
        return [part.decode('ascii') for part in value.split(b'\0') if part]
    if isinstance(value, str):
        return [part for part in value.split('\0') if part]
    if isinstance(value, list):
        return [part for item in value for part in nul_strings(item)]
    raise ValueError('unexpected IORegistry compatible value')


def one_property_entry(*args):
    entries = plist_command('/usr/sbin/ioreg', '-a', *args)
    if not isinstance(entries, list) or len(entries) != 1 or not isinstance(entries[0], dict):
        raise ValueError('ambiguous IORegistry target entry')
    return entries[0]


def detect_host():
    """Cross-check the stock XNU machine suffix against the device tree."""
    if command('/usr/bin/uname', '-m') != 'arm64':
        raise ValueError('an Apple silicon Mac is required')
    if command('/usr/sbin/sysctl', '-n', 'kern.hv_vmm_present') != '0':
        raise ValueError('run on the physical Mac, not a virtual machine')
    model = command('/usr/sbin/sysctl', '-n', 'hw.model')
    if not re.fullmatch(r'(?:Mac|MacBookPro|MacBookAir|Macmini|MacStudio|MacPro|iMac)\d+,\d+', model):
        raise ValueError('unexpected Mac model identifier')
    build = command('/usr/bin/sw_vers', '-buildVersion')
    kernel_version = command('/usr/bin/uname', '-v')
    match = re.search(r'root:(xnu-[0-9.]+)(?:~\d+)?/RELEASE_ARM64_(T\d+)\b', kernel_version)
    if not match:
        raise ValueError('running kernel is not a stock physical ARM64 release')
    arm_io = one_property_entry('-p', 'IODeviceTree', '-r', '-n', 'arm-io', '-d', '1')
    compatibles = nul_strings(arm_io.get('compatible'))
    socs = {part.upper().removeprefix('ARM-IO,') for part in compatibles
            if re.fullmatch(r'arm-io,t\d+', part, re.IGNORECASE)}
    if socs != {match.group(2)}:
        raise ValueError('running kernel machine and device-tree SoC disagree')
    platform = one_property_entry('-r', '-d', '1', '-c', 'IOPlatformExpertDevice')
    platforms = nul_strings(platform.get('compatible'))
    boards = {part.lower() for part in platforms
              if re.fullmatch(r'J[A-Za-z0-9]+AP', part)}
    if len(boards) != 1 or model not in platforms:
        raise ValueError('ambiguous board or Mac model in IORegistry')
    kernel_uuid = command('/usr/sbin/sysctl', '-n', 'kern.uuid').upper()
    try:
        kernel_uuid = str(uuid.UUID(kernel_uuid)).upper()
    except ValueError as error:
        raise ValueError('running kernel UUID is invalid') from error
    return {'model': model, 'board': next(iter(boards)), 'build': build,
            'machine': match.group(2), 'stock_kernel_uuid': kernel_uuid,
            'xnu_version': match.group(1), 'kernel_version': kernel_version}


def pinned_inputs():
    config = json.loads(DEPENDENCIES.read_text())
    match = re.fullmatch(r'macOS (\d+\.\d+)(?:\.\d+)? \(([A-Za-z0-9]+)\)',
                         config['release'])
    if not match:
        raise ValueError('invalid pinned release description')
    kdk_name = config['kdk'].get('bundle') or Path(config['kdk']['filename']).with_suffix('.kdk').name
    if Path(kdk_name).name != kdk_name or not kdk_name.endswith('.kdk'):
        raise ValueError('invalid pinned KDK bundle name')
    return config, match.group(2), match.group(1), kdk_name


def pinned_host(host, config, build, sdk):
    if host['build'] != build:
        raise ValueError(f'host build {host["build"]} differs from pinned {build}')
    if host['machine'] not in PINNED_MACHINE_CONFIGS:
        raise ValueError(f'XNU machine {host["machine"]} is unsupported by pinned source')
    if host['xnu_version'] != config['sources']['xnu'][0]:
        raise ValueError('running stock XNU version differs from pinned source')
    if not host['kernel_version'].startswith('Darwin Kernel Version ' + config['darwin_version'] + ':'):
        raise ValueError('running Darwin kernel version differs from pinned source')
    actual_sdk = command('/usr/bin/xcrun', '--sdk', 'macosx', '--show-sdk-version')
    if actual_sdk != sdk:
        raise ValueError(f'macOS SDK {actual_sdk} differs from pinned {sdk}')


def source_status(machine, config):
    if not SOURCE.exists():
        return {'state': 'missing', 'path': str(SOURCE)}
    commit = command('/usr/bin/git', '-C', str(SOURCE), 'rev-parse', 'HEAD')
    if commit != config['sources']['xnu'][1]:
        raise ValueError('local XNU source revision differs from pinned revision')
    definitions = SOURCE / 'makedefs/MakeInc.def'
    text = definitions.read_text()
    declarations = re.findall(r'^SUPPORTED_ARM64_MACHINE_CONFIGS\s*=\s*(.+)$', text, re.M)
    configs = {name for declaration in declarations for name in declaration.split()}
    if machine not in configs:
        raise ValueError('local XNU source does not support the detected machine')
    return {'state': 'verified', 'path': str(SOURCE), 'commit': commit}


def digest(path):
    sha = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            sha.update(block)
    return sha.hexdigest()


def kdk_status(host, build, kdk_name, *, require_local=False):
    local = OUT / kdk_name
    installed = Path('/Library/Developer/KDKs') / kdk_name
    if local.exists():
        selected = local
    elif not require_local and installed.exists():
        selected = installed
    else:
        selected = None
    if selected is None:
        return {'state': 'missing', 'expected_local_path': str(local)}
    info = selected / 'System/Library/CoreServices/SystemVersion.plist'
    if not info.is_file() or plistlib.loads(info.read_bytes()).get('ProductBuildVersion') != build:
        raise ValueError('KDK does not match the pinned macOS build')
    machine = host['machine'].lower()
    kernels = selected / 'System/Library/Kernels'
    release = kernels / ('kernel.release.' + machine)
    development = kernels / ('kernel.development.' + machine)
    archive = selected / 'System/Library/KernelSupport' / (
        'lib' + host['machine'] + '.os.DEVELOPMENT.a')
    if not all(path.is_file() for path in (release, development, archive)):
        raise ValueError('matching KDK kernel or machine support archive is missing')
    uuids = re.findall(r'UUID: ([A-F0-9-]+) \(arm64e\)',
                       command('/usr/bin/xcrun', 'dwarfdump', '--uuid', str(release)))
    if len(uuids) != 1 or uuids[0] != host['stock_kernel_uuid']:
        raise ValueError('KDK release kernel UUID differs from the running stock kernel')
    return {'state': 'verified', 'path': str(selected),
            'release_kernel_sha256': digest(release),
            'development_kernel_sha256': digest(development),
            'support_archive_sha256': digest(archive),
            'stock_kernel_uuid': uuids[0]}


def inspect(*, require_local_kdk=False):
    host = detect_host()
    config, build, sdk, kdk_name = pinned_inputs()
    pinned_host(host, config, build, sdk)
    source = source_status(host['machine'], config)
    kdk = kdk_status(host, build, kdk_name, require_local=require_local_kdk)
    return {'schema': 1, 'action': 'read-only host kernel build plan',
            'target': host, 'pinned_release': config['release'],
            'sdk_version': sdk, 'source': source, 'kdk': kdk,
            'prepare_required': source['state'] == 'missing' or kdk['state'] == 'missing',
            'compile_only': True, 'kernel_collection_linked': False,
            'installed': False, 'boot_qualified': False}


def build():
    """Prepare pinned inputs, recheck the host, compile, and bind a receipt."""
    initial = inspect()
    machine = initial['target']['machine']
    subprocess.run([sys.executable, str(BUILD_SCRIPT), '--prepare', '--machine', machine],
                   check=True, stdout=sys.stderr)
    ready = inspect(require_local_kdk=True)
    if ready['prepare_required'] or ready['target'] != initial['target']:
        raise ValueError('host or pinned build inputs changed during preparation')
    subprocess.run([sys.executable, str(BUILD_SCRIPT), '--build', '--machine', machine],
                   check=True, stdout=sys.stderr)
    finished = inspect(require_local_kdk=True)
    if finished['target'] != initial['target'] or finished['source'] != ready['source'] or finished['kdk'] != ready['kdk']:
        raise ValueError('host or pinned build inputs changed during compilation')
    report_path = (OUT / 'kernel-build-result.json' if machine == 'T6020' else
                   OUT / 'vmapple/kernel-build-result.json' if machine == 'VMAPPLE' else
                   OUT / machine.lower() / 'kernel-build-result.json')
    report = json.loads(report_path.read_text())
    expected = (OUT / 'xnu/BUILD/obj' / ('DEVELOPMENT_ARM64_' + machine) /
                ('kernel.development.' + machine.lower())).resolve()
    artifact = report.get('artifact', {})
    kernel = Path(artifact.get('kernel', '')).resolve()
    if (report.get('state') != 'built' or report.get('returncode') != 0 or
            report.get('machine') != machine or
            report.get('pinned_build') != initial['target']['build'] or
            kernel != expected or not kernel.is_file() or
            artifact.get('sha256') != digest(kernel) or
            artifact.get('architecture') != 'arm64e'):
        raise ValueError('kernel build receipt or artifact did not verify')
    receipt = {'schema': 1, 'state': 'compiled', 'target': finished['target'],
               'pinned_release': finished['pinned_release'],
               'sdk_version': finished['sdk_version'],
               'source': finished['source'], 'kdk': finished['kdk'],
               'kernel': {'path': str(kernel), 'sha256': artifact['sha256'],
                          'uuid': artifact['uuid'], 'architecture': 'arm64e'},
               'build_report': str(report_path), 'compile_only': True,
               'kernel_collection_linked': False, 'installed': False,
               'boot_qualified': False}
    target = finished['target']
    directory = OUT / 'host-builds' / target['build'] / (
        target['model'] + '-' + target['board'] + '-' + machine.lower())
    directory.mkdir(parents=True, exist_ok=True)
    destination = directory / 'build-receipt.json'
    temporary = directory / ('.build-receipt-' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('x') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        temporary.replace(destination)
    finally:
        temporary.unlink(missing_ok=True)
    return {'receipt': str(destination), **receipt}


def inspect_linux_personality():
    """Plan the full experimental personality for this detected host only."""
    plan = inspect()
    machine = plan['target']['machine']
    if machine not in startup_archive.SUPPORT:
        raise ValueError(f'Linux startup bridge is not qualified for {machine}')
    return dict(plan, profile='linux-personality',
                physical_init_selection=True, linux_personality_compiled=False,
                arch_userspace_booted=False)


def build_linux_personality():
    """Compile the full personality after the machine-matched baseline gate."""
    initial = inspect_linux_personality()
    baseline = build()
    if baseline['target'] != initial['target']:
        raise ValueError('host changed during baseline compilation')
    machine = initial['target']['machine']
    command_line = [sys.executable, str(PERSONALITY_SCRIPT), '--machine', machine,
                    '--no-lto', '--no-bti', '--with-linux-mounts', '--with-physical-boot']
    result = subprocess.run(command_line, check=True, text=True, stdout=subprocess.PIPE)
    try:
        report = json.loads(result.stdout)
    except json.JSONDecodeError as error:
        raise ValueError('personality builder did not return one JSON report') from error
    finished = inspect_linux_personality()
    kernel = Path(report.get('kernel', '')).resolve()
    expected_root = (OUT / machine.lower()).resolve()
    expected_name = 'kernel.development.' + machine.lower()
    if (finished['target'] != initial['target'] or
            report.get('state') != 'built' or report.get('returncode') != 0 or
            report.get('machine') != machine or not report.get('source_restored') or
            not report.get('physical_boot_experiment') or
            not report.get('linux_mounts_experiment') or
            not report.get('bti_enforcement_disabled') or
            kernel.name != expected_name or not kernel.is_relative_to(expected_root) or
            not kernel.is_file() or report.get('kernel_sha256') != digest(kernel)):
        raise ValueError('Linux personality build or artifact did not verify')
    uuid_output = report.get('uuid_output', '')
    found = re.findall(r'UUID: ([A-F0-9-]+) \(arm64e\)', uuid_output)
    if len(found) != 1:
        raise ValueError('Linux personality kernel UUID did not verify')
    report_path = kernel.parents[2] / 'build-result.json'
    if not report_path.is_file() or json.loads(report_path.read_text()) != report:
        raise ValueError('Linux personality build report changed')
    receipt = {'schema': 1, 'state': 'compiled', 'profile': 'linux-personality',
               'target': finished['target'], 'pinned_release': finished['pinned_release'],
               'sdk_version': finished['sdk_version'], 'source': finished['source'],
               'kdk': finished['kdk'],
               'kernel': {'path': str(kernel), 'sha256': report['kernel_sha256'],
                          'uuid': found[0], 'architecture': 'arm64e'},
               'build_report': str(report_path), 'physical_init_selection': True,
               'compile_only': True, 'kernel_collection_linked': False,
               'installed': False, 'boot_qualified': False, 'arch_userspace_booted': False}
    target = finished['target']
    directory = OUT / 'host-builds' / target['build'] / (
        target['model'] + '-' + target['board'] + '-' + machine.lower())
    directory.mkdir(parents=True, exist_ok=True)
    destination = directory / 'linux-personality-receipt.json'
    temporary = directory / ('.linux-personality-receipt-' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('x') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        temporary.replace(destination)
    finally:
        temporary.unlink(missing_ok=True)
    return {'receipt': str(destination), **receipt}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', action='store_true',
                        help='prepare pinned inputs and compile for this physical Mac')
    parser.add_argument('--profile', choices=('probe', 'linux'), default='probe',
                        help='probe-only kernel or full experimental Linux personality')
    args = parser.parse_args()
    try:
        result = (build_linux_personality() if args.build else inspect_linux_personality()) \
            if args.profile == 'linux' else (build() if args.build else inspect())
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError,
            json.JSONDecodeError) as error:
        parser.exit(1, f'Mac kernel build refused: {error}\n')


if __name__ == '__main__':
    main()
