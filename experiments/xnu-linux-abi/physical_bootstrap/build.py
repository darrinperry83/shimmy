#!/usr/bin/env python3
"""Build and inspect the offline native PID1 candidate; never stage or boot it."""

import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ABI = HERE.parent
OUT = ABI / 'out/physical-bootstrap'
SOURCE = HERE / 'rdxnu_init.c'
ARTIFACT = OUT / 'rdxnu-init'
RECEIPT = OUT / 'receipt.json'
CONTAINER = '71CB02F7-8FE9-453F-85EA-C6E801ADF9EE'
ARCHIVE = '647f73a696cfd7a0c364303ee383ba22a92dea1e0db0c95e5c4b0a636cc181ae'
TEST_VOLUME = 'E29F545F-30D6-4978-81A7-A3117E41FD9B'
EVIDENCE = ABI / 'installer/evidence.json'


def run(*args, check=True):
    return subprocess.run(args, check=check, text=True, capture_output=True)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    run('xcrun', 'clang', '-arch', 'arm64', '-O2', '-Wall', '-Wextra', '-Werror',
        '-Wno-deprecated-declarations', '-framework', 'IOKit', '-framework',
        'CoreFoundation', str(SOURCE), '-o', str(ARTIFACT))
    run('/usr/bin/codesign', '--force', '--sign', '-', '--timestamp=none', str(ARTIFACT))
    run('/usr/bin/codesign', '--verify', '--strict', str(ARTIFACT))
    info = run('/usr/bin/file', str(ARTIFACT)).stdout.strip()
    if 'Mach-O 64-bit executable arm64' not in info:
        raise RuntimeError(f'unexpected bootstrap architecture: {info}')
    libraries = run('/usr/bin/otool', '-L', str(ARTIFACT)).stdout
    load = run('/usr/bin/otool', '-l', str(ARTIFACT)).stdout
    if 'name /usr/lib/dyld ' not in load:
        raise RuntimeError('bootstrap lacks the expected dynamic linker load command')
    direct = [line.strip().split(' (', 1)[0] for line in libraries.splitlines()[1:]
              if line.strip()]
    expected = {
        '/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit',
        '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation',
        '/usr/lib/libSystem.B.dylib',
    }
    if set(direct) != expected:
        raise RuntimeError(f'unexpected bootstrap direct dependencies: {direct}')
    if run(str(ARTIFACT), '--check-native-devfs').returncode or \
            run(str(ARTIFACT), '--check-native-tty-interfaces').returncode:
        raise RuntimeError('native host devfs or tty interface check failed')
    handoff = (f'RDXNU_ARCH_ROOT_V1\ncontainer_uuid={CONTAINER}\n'
               f'volume_uuid={TEST_VOLUME}\nmount_path=/rdxnu/arch-root\n'
               f'archive_sha256={ARCHIVE}\n')
    with tempfile.TemporaryDirectory(prefix='rdxnu-init-test-') as temp:
        if run(str(ARTIFACT), '--check-devfs-path', temp, check=False).returncode != 8:
            raise RuntimeError('empty directory was accepted as devfs')
        valid = Path(temp) / 'valid.conf'
        invalid = Path(temp) / 'invalid.conf'
        valid.write_text(handoff)
        positive = run(str(ARTIFACT), '--check-handoff', str(valid))
        if positive.returncode or 'RDXNU_INIT_HANDOFF_OK' not in positive.stdout:
            raise RuntimeError('handoff parser smoke checks failed')
        for bad in (handoff.replace(TEST_VOLUME, TEST_VOLUME.lower()),
                    handoff.replace(CONTAINER, '00000000-0000-0000-0000-000000000000'),
                    handoff.replace(ARCHIVE, '0'*64),
                    handoff.replace('/rdxnu/arch-root', '/tmp/other-root'),
                    handoff.rstrip('\n'),
                    handoff + 'extra=yes\n'):
            invalid.write_text(bad)
            negative = run(str(ARTIFACT), '--check-handoff', str(invalid), check=False)
            if negative.returncode != 2:
                raise RuntimeError('invalid handoff was accepted')
        marker = Path(temp) / 'marker.json'
        deployed = dict(schema=1, state='deployed', volume_uuid=TEST_VOLUME,
                        container_uuid=CONTAINER, boot_mountpoint='/rdxnu/arch-root',
                        archive_sha256=ARCHIVE, package_database_count=172,
                        required_files_verified=20)
        marker.write_text(json.dumps(deployed, indent=2) + '\n')
        if run(str(ARTIFACT), '--check-marker', str(marker), str(valid)).returncode:
            raise RuntimeError('deployment marker rejected')
        deployed['required_files_verified'] = 19
        marker.write_text(json.dumps(deployed, indent=2) + '\n')
        if run(str(ARTIFACT), '--check-marker', str(marker), str(valid), check=False).returncode != 6:
            raise RuntimeError('invalid deployment marker accepted')
        evidence = json.loads(EVIDENCE.read_text())['root_artifact']
        archive = ABI / evidence['root_archive']
        if not archive.is_file() or evidence['archive_sha256'] != ARCHIVE:
            raise RuntimeError('pinned Arch archive unavailable or changed')
        extraction = Path(temp) / 'arch-files'
        extraction.mkdir()
        run('/usr/bin/tar', '-xzf', str(archive), '-C', str(extraction),
            './lib', './usr/bin/bash', './usr/lib/ld-linux-aarch64.so.1',
            './usr/lib/systemd/systemd')
        if run(str(ARTIFACT), '--check-binaries', str(extraction)).returncode:
            raise RuntimeError('pinned Arch binaries rejected')
        systemd = extraction / 'usr/lib/systemd/systemd'
        with systemd.open('r+b') as stream:
            stream.seek(64)
            old = stream.read(1)
            stream.seek(64)
            stream.write(bytes([old[0] ^ 1]))
        if run(str(ARTIFACT), '--check-binaries', str(extraction), check=False).returncode != 5:
            raise RuntimeError('tampered Arch systemd accepted')
    receipt = {
        'schema': 1,
        'artifact': str(ARTIFACT.relative_to(ABI)),
        'destination': '/sbin/rdxnu-init',
        'sha256': sha(ARTIFACT),
        'source_sha256': sha(SOURCE),
        'architecture': 'arm64',
        'code_signature': 'ad-hoc, codesign --verify --strict passed',
        'dylinker': '/usr/lib/dyld',
        'direct_dylibs': direct,
        'mount_helper': '/sbin/mount_apfs',
        'observed_target_stub_missing_directories': ['/sbin', '/rdxnu', '/dev'],
        'arch_elf_command_gate': {
            'program': '/usr/bin/bash',
            'argument': '--version',
            'program_sha256': 'd120d580a7fa09f22742a9648b836c32cdd321d56b0fd622f18016b092ffa3a1',
            'pass_marker': 'RDXNU_INIT ARCH_ELF_COMMAND_PASS',
            'timeout_seconds': 15,
            'physical_result': 'unexecuted',
        },
        'device_setup': {
            'system_devfs_required_before_init': True,
            'arch_root_devfs_mount': '/rdxnu/arch-root/dev',
            'arch_root_devfs_mount_physical_result': 'unexecuted',
            'native_console_output_physical_result': 'unexecuted',
            'physical_hid_keyboard_input_verified': False,
            'serial_console_input_verified': False,
        },
        'observed_host_runtime_closure': {
            'transitive_images': 163,
            'images_without_standalone_files': 160,
            'arm64e_cache_files': 13,
            'arm64e_cache_bytes': 5800706048,
            'mount_helper_additional_hard_images': 0,
            'source': 'read-only local dyld closure analysis; no boot proof',
        },
        'runtime_closure_verified': False,
        'bootable': False,
        'blocking_gates': [
            'dynamic linker and linked library closure not present/proven on System stub',
            'System stub lacks required /sbin, /rdxnu, and /dev bootstrap paths',
            'XNU devfs mount on stub /dev and second native devfs mount on Arch /dev have not been boot-tested',
            'mount_apfs and its APFS.framework/runtime closure not present/proven on System stub',
            'physical process-1 mount and original Arch Bash ELF command have not been boot-tested',
            'physical HID and serial console input have not been proven',
            'full original Arch systemd boot remains unqualified',
        ],
        'host_checks': {
            'handoff_valid_accepted': True,
            'handoff_invalid_rejected': True,
            'deployment_marker_valid_accepted': True,
            'deployment_marker_invalid_rejected': True,
            'pinned_arch_binaries_accepted': True,
            'pinned_arch_bash_accepted': True,
            'native_host_devfs_nodes_passed': True,
            'native_host_pty_and_console_tty_interfaces_passed': True,
            'empty_directory_rejected_as_devfs': True,
            'tampered_arch_systemd_rejected': True,
            'interactive_login_verified': False,
            'codesign_strict_passed': True,
            'otool_dependency_inventory_passed': True,
        },
    }
    RECEIPT.write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps(receipt, indent=2))


if __name__ == '__main__':
    main()
