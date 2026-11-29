#!/usr/bin/env python3
"""Stage the opt-in core VM test and a separate known-working rollback bundle.

Does not install, authenticate or change host/guest boot configuration.
"""
import hashlib
import json
from pathlib import Path
import plistlib
import shutil

from audit_personality import verify_build_collection

ABI = Path(__file__).resolve().parent
CORE_HOST = ABI.parent / 'linux-on-xnu/xnu-host'
OUT = ABI / 'out/vmapple'
BASELINE = 'baseline-no-lto-no-bti-svc-probe-elf-arch-loader-linux-console-terminal'


def stage(name, candidate, core=False, memory=False, filemap=False, files=False, startup=False, paths=False, process=False, interp=False, events=False, reactor=False, launch=False, subreaper=False, domain=False, pid=False, mounts=False, vm_agent=False, hid_server=False, defer_boot_tests=False):
    report = json.loads((candidate / 'collection-result.json').read_text())
    build = json.loads((candidate / 'build-result.json').read_text())
    if mounts:
        verify_build_collection(build, report)
    data = Path(report['collection']).read_bytes()
    if hashlib.sha256(data).hexdigest() != report['sha256']:
        raise ValueError('collection changed')
    if not build['source_restored'] or report.get('linux_core_experiment', False) != core:
        raise ValueError('unexpected kernel build profile')
    if report.get('linux_memory_experiment', False) != memory:
        raise ValueError('unexpected Linux memory build profile')
    if report.get('linux_filemap_experiment', False) != filemap:
        raise ValueError('unexpected Linux filemap build profile')
    if report.get('linux_files_experiment', False) != files:
        raise ValueError('unexpected Linux files build profile')
    if report.get('linux_startup_experiment', False) != startup:
        raise ValueError('unexpected Linux startup build profile')
    if report.get('linux_paths_experiment',False) != paths:
        raise ValueError('unexpected Linux paths build profile')
    if report.get('linux_process_experiment',False) != process:
        raise ValueError('unexpected Linux process build profile')
    if report.get('linux_interp_experiment',False) != interp:
        raise ValueError('unexpected Linux interpreter build profile')
    if report.get('linux_events_experiment',False) != events:
        raise ValueError('unexpected Linux event build profile')
    if report.get('linux_launch_experiment',False) != launch:
        raise ValueError('unexpected Linux launch build profile')
    if report.get('linux_subreaper_experiment',False) != subreaper:
        raise ValueError('unexpected Linux subreaper build profile')
    if report.get('linux_domain_experiment',False) != domain:
        raise ValueError('unexpected Linux domain build profile')
    if report.get('linux_mounts_experiment',False) != mounts:
        raise ValueError('unexpected mount build profile')
    if report.get('linux_pid_experiment',False) != pid:
        raise ValueError('unexpected Linux PID build profile')
    if report.get('linux_reactor_experiment',False) != reactor:
        raise ValueError('unexpected Linux reactor build profile')
    if not report['exact_control_driver_uuids'] or not report['bti_enforcement_disabled'] or report['configuration'] != 'DEVELOPMENT':
        raise ValueError('expected diagnostic VM driver-preserving candidate')
    if startup:
        # macOS virtiofs may cache overwritten host files in Recovery. Give
        # each kernel, fixture, and staging recipe a distinct host filename.
        material=Path(__file__).read_bytes()
        material+=b'defer-boot-tests=1' if defer_boot_tests else b'defer-boot-tests=0'
        material+=b'vm-hid-server=1' if hid_server else b'vm-hid-server=0'
        if vm_agent:
            material+=(ABI/'out/vm-agent/tart-guest-agent').read_bytes()
        for filename in ('startup-probe','startup-run'):
            material+=(ABI/'out/startup'/filename).read_bytes()
        if paths:
            for filename in ('paths-probe','paths-run'):
                material+=(ABI/'out/paths'/filename).read_bytes()
        if process:
            for filename in ('process-probe','process-run'):
                material+=(ABI/'out/process'/filename).read_bytes()
            material+=(ABI/'out/process/arch-printf').read_bytes()
        if interp:
            material+=(ABI/'out/interp/verification.json').read_bytes()
            material+=(ABI/'out/interp/interp-run').read_bytes()
        if events:
            for filename in ('events-probe','events-run'):
                material+=(ABI/'out/events'/filename).read_bytes()
        if reactor:
            material+=(ABI/'out/reactor/verification.json').read_bytes()
            for filename in ('reactor-probe','reactor-run','sd-event-run'):
                material+=(ABI/'out/reactor'/filename).read_bytes()
        if launch:
            material+=(ABI/'out/launch/verification.json').read_bytes()
            material+=(ABI/'out/launch/launch-run').read_bytes()
        if subreaper:
            material+=(ABI/'out/init/verification.json').read_bytes()
            for filename in ('init-probe','init-run'):
                material+=(ABI/'out/init'/filename).read_bytes()
        if domain:
            material+=(ABI/'out/init/domain-verification.json').read_bytes()
            for filename in ('domain-probe','domain-run'):
                material+=(ABI/'out/init'/filename).read_bytes()
        if pid:
            material+=(ABI/'out/pid/verification.json').read_bytes()
            for filename in ('pid-probe','pid-run','pid-manager-run'):
                material+=(ABI/'out/pid'/filename).read_bytes()
        if mounts:
            material+=(ABI/'out/mounts/verification.json').read_bytes()
            for filename in ('mounts-probe','mounts-run'):
                material+=(ABI/'out/mounts'/filename).read_bytes()
        token=hashlib.sha256(material).hexdigest()[:8]
        name+=f'-{report["kernel_uuid"][:8].lower()}-{token}'
    results = OUT / 'results'
    results.mkdir(exist_ok=True)
    shutil.copy2(report['collection'], results / f'{name}.kc')
    boot = (ABI / 'terminal/guest_boot.sh').read_text()
    if core:
        anchor = '"$base/display-output"'
        if boot.count(anchor) != 1:
            raise ValueError('unexpected terminal test script')
        boot = boot.replace(anchor, (CORE_HOST / 'guest_test.inc').read_text() + '\n' + anchor)
    extra_files = ''
    if vm_agent:
        if not mounts:raise ValueError('guest RPC is opt-in for the disposable mount batch only')
        artifact=ABI/'out/vm-agent/tart-guest-agent'
        digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
        shutil.copy2(artifact,results/f'{name}-vm-agent')
        extra_files+=f'[ "$("$directory/sha256" "$share/{name}-vm-agent")" = {digest} ] || exit 1\n'
        extra_files+=f'cp "$share/{name}-vm-agent" "$data/Library/RDXNU-P0/vm-agent"\nchmod 755 "$data/Library/RDXNU-P0/vm-agent"\nchown root:wheel "$data/Library/RDXNU-P0/vm-agent"\n'
        launcher='''#!/bin/sh
set -eu
[ "$(sysctl -n kern.hv_vmm_present)" = 1 ] || exit 0
case "$(uname -v)" in *ARM64_VMAPPLE*) ;; *) exit 0 ;; esac
[ "$(sysctl -n kern.uuid)" = "@UUID@" ] || exit 0
exec /Library/RDXNU-P0/vm-agent --run-rpc
'''.replace('@UUID@',report['kernel_uuid'])
        (results/f'{name}-vm-agent-start.sh').write_text(launcher)
        agent_job=dict(Label='org.rdxnu.vm-agent',RunAtLoad=True,KeepAlive=dict(SuccessfulExit=False),
                       ProgramArguments=['/bin/sh',f'/Library/RDXNU-P0/{name}-vm-agent-start.sh'],
                       StandardOutPath='/var/tmp/rdxnu-vm-agent.log',StandardErrorPath='/var/tmp/rdxnu-vm-agent.log')
        (results/f'{name}-vm-agent.plist').write_bytes(plistlib.dumps(agent_job))
        for source,target,mode in ((f'{name}-vm-agent-start.sh',f'Library/RDXNU-P0/{name}-vm-agent-start.sh',755),
                                   (f'{name}-vm-agent.plist','Library/LaunchDaemons/org.rdxnu.vm-agent.plist',644)):
            digest_file=hashlib.sha256((results/source).read_bytes()).hexdigest()
            extra_files+=f'[ "$("$directory/sha256" "$share/{source}")" = {digest_file} ] || exit 1\n'
            extra_files+=f'cp "$share/{source}" "$data/{target}"\nchmod {mode} "$data/{target}"\nchown root:wheel "$data/{target}"\n'
        report['vm_debug_rpc']=dict(binary_sha256=digest,scope='Disposable VM native command execution over virtio sockets; not Linux userspace qualification')
    if memory:
        verification = json.loads((ABI / 'out/memory/verification.json').read_text())
        if 'XNU_MEMORY_PERSONALITY_PASS' not in verification.get('linux_reference', ''):
            raise ValueError('Linux memory reference must pass before staging')
        elf = ABI / 'out/memory/memory-probe'
        if hashlib.sha256(elf.read_bytes()).hexdigest() != verification['linux_elf_sha256']:
            raise ValueError('Linux memory fixture changed')
        for filename in ('memory-probe', 'memory-run'):
            artifact = ABI / 'out/memory' / filename
            digest = hashlib.sha256(artifact.read_bytes()).hexdigest()
            shutil.copy2(artifact,results / filename)
            extra_files += f'[ "$("$directory/sha256" "$share/{filename}")" = {digest} ] || exit 1\n'
            extra_files += f'cp "$share/{filename}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        anchor = '"$base/display-output" "$base/run-pty" "$base/read-probe"'
        if boot.count(anchor) != 1:
            raise ValueError('unexpected terminal display test')
        boot = boot.replace(anchor, '"$base/memory-run" "$base/memory-probe"\n' +
                            '"$base/display-output" "$base/memory-run" "$base/memory-probe"')
    if filemap:
        verification = json.loads((ABI / 'out/memory/filemap-verification.json').read_text())
        if 'XNU_FILEMAP_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux filemap reference must pass before staging')
        elf = ABI / 'out/memory/filemap-probe'
        if hashlib.sha256(elf.read_bytes()).hexdigest() != verification['linux_elf_sha256']:
            raise ValueError('Linux filemap fixture changed')
        for filename in ('filemap-probe','filemap-run'):
            artifact = ABI / 'out/memory' / filename
            digest = hashlib.sha256(artifact.read_bytes()).hexdigest()
            shutil.copy2(artifact,results / filename)
            extra_files += f'[ "$("$directory/sha256" "$share/{filename}")" = {digest} ] || exit 1\n'
            extra_files += f'cp "$share/{filename}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        boot = boot.replace('"$base/display-output" "$base/memory-run" "$base/memory-probe"',
                            '"$base/filemap-run" "$base/filemap-probe"\n' +
                            '"$base/display-output" "$base/filemap-run" "$base/filemap-probe"')
    if files:
        verification = json.loads((ABI / 'out/files/verification.json').read_text())
        if 'XNU_FILES_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux files reference must pass before staging')
        elf = ABI / 'out/files/files-probe'
        if hashlib.sha256(elf.read_bytes()).hexdigest() != verification['linux_elf_sha256']:
            raise ValueError('Linux files fixture changed')
        for filename in ('files-probe','files-run'):
            artifact = ABI / 'out/files' / filename
            digest = hashlib.sha256(artifact.read_bytes()).hexdigest()
            shutil.copy2(artifact,results / filename)
            extra_files += f'[ "$("$directory/sha256" "$share/{filename}")" = {digest} ] || exit 1\n'
            extra_files += f'cp "$share/{filename}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        boot = boot.replace('"$base/display-output" "$base/filemap-run" "$base/filemap-probe"',
                            '"$base/files-run" "$base/files-probe"\n' +
                            '"$base/display-output" "$base/files-run" "$base/files-probe"')
    if startup:
        verification=json.loads((ABI/'out/startup/verification.json').read_text())
        if 'XNU_STARTUP_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux startup reference must pass before staging')
        if hashlib.sha256((ABI/'out/startup/startup-probe').read_bytes()).hexdigest()!=verification['linux_elf_sha256']:
            raise ValueError('Linux startup fixture changed')
        for filename in ('startup-probe','startup-run'):
            artifact=ABI/'out/startup'/filename
            digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            staged_name=f'{name}-{filename}'
            shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        reference=json.loads((ABI/'out/systemd/reference.json').read_text())
        if not reference['linux_reference_pass']:raise ValueError('systemd Linux reference missing')
        for relative,digest in reference['files'].items():
            artifact=ABI/'out/systemd/rootfs'/relative
            if hashlib.sha256(artifact.read_bytes()).hexdigest()!=digest:raise ValueError(f'systemd artifact changed: {relative}')
            staged=results/'systemd'/relative;staged.parent.mkdir(parents=True,exist_ok=True)
            shutil.copy2(artifact,staged)
            extra_files+=f'[ "$("$directory/sha256" "$share/systemd/{relative}")" = {digest} ] || exit 1\n'
            extra_files+=f'mkdir -p "$data/Library/RDXNU-P0/systemd/{Path(relative).parent}"\ncp "$share/systemd/{relative}" "$data/Library/RDXNU-P0/systemd/{relative}"\nchmod 755 "$data/Library/RDXNU-P0/systemd/{relative}"\n'
        (results/'systemd-expected-version.txt').write_text(reference['version_output'])
        extra_files+='cp "$share/systemd-expected-version.txt" "$data/Library/RDXNU-P0/systemd-expected-version.txt"\n'
        systemd_test='''"$base/startup-run" "$base/startup-probe"
systemdlog=/var/tmp/rdxnu-systemd-version.log
systemderr=/var/tmp/rdxnu-systemd-version-stderr.log
if "$base/run-arch" "$base/systemd/usr/lib/ld-linux-aarch64.so.1" --inhibit-cache --library-path "$base/systemd/usr/lib/systemd:$base/systemd/usr/lib" "$base/systemd/usr/lib/systemd/systemd" --version > "$systemdlog" 2> "$systemderr"; then
    head -n 2 "$systemdlog" > /var/tmp/rdxnu-systemd-version-only.log
    if cmp -s /var/tmp/rdxnu-systemd-version-only.log "$base/systemd-expected-version.txt"; then
        echo XNU_SYSTEMD_VERSION_PASS
    else
        echo XNU_SYSTEMD_VERSION_OUTPUT_MISMATCH
    fi
else
    echo XNU_SYSTEMD_VERSION_NOT_YET
fi
cat "$systemdlog"
cat "$systemderr"
"$base/display-output" /bin/cat "$systemdlog"'''
        boot=boot.replace('"$base/display-output" "$base/files-run" "$base/files-probe"',systemd_test)
        boot=boot.replace('    if [ -d "$shared" ]; then',
            '    if [ -d "$shared" ]; then\n        cp /var/tmp/rdxnu-systemd-version.log "$shared/systemd-version.log" 2>/dev/null || true\n        cp /var/tmp/rdxnu-systemd-version-stderr.log "$shared/systemd-version-stderr.log" 2>/dev/null || true')
    if paths:
        verification=json.loads((ABI/'out/paths/verification.json').read_text())
        if 'XNU_PATHS_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux paths reference must pass before staging')
        if hashlib.sha256((ABI/'out/paths/paths-probe').read_bytes()).hexdigest()!=verification['linux_elf_sha256']:
            raise ValueError('Linux paths fixture changed')
        for filename in ('paths-probe','paths-run'):
            artifact=ABI/'out/paths'/filename
            digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            staged_name=f'{name}-{filename}'
            shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        boot=boot.replace('"$base/startup-run" "$base/startup-probe"',
            '"$base/startup-run" "$base/startup-probe"\n"$base/paths-run" "$base/paths-probe"')
    if process:
        verification=json.loads((ABI/'out/process/verification.json').read_text())
        if 'XNU_PROCESS_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux process reference must pass before staging')
        if hashlib.sha256((ABI/'out/process/process-probe').read_bytes()).hexdigest()!=verification['linux_elf_sha256']:
            raise ValueError('Linux process fixture changed')
        for filename in ('process-probe','process-run'):
            artifact=ABI/'out/process'/filename
            digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            staged_name=f'{name}-{filename}'
            shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        artifact=ABI/'out/process/arch-printf'
        digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
        if digest!=verification['arch_printf_sha256']:raise ValueError('Arch printf changed')
        staged_name=f'{name}-arch-printf'
        shutil.copy2(artifact,results/staged_name)
        extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
        extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/arch-printf"\nchmod 755 "$data/Library/RDXNU-P0/arch-printf"\nchown root:wheel "$data/Library/RDXNU-P0/arch-printf"\n'
        boot=boot.replace('"$base/paths-run" "$base/paths-probe"',
            '"$base/paths-run" "$base/paths-probe"\n"$base/process-run" "$base/process-probe"')
    if interp:
        verification=json.loads((ABI/'out/interp/verification.json').read_text())
        if not verification['linux_reference_pass']:raise ValueError('interpreter Linux reference must pass')
        root='$data/Library/RDXNU-P0/interp-root'
        for relative,digest in verification['files'].items():
            artifact=ABI/'out/interp/rootfs'/relative
            if hashlib.sha256(artifact.read_bytes()).hexdigest()!=digest:raise ValueError(f'interpreter root changed: {relative}')
            staged_name=f'{name}-root/{relative}'
            staged=results/staged_name;staged.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(artifact,staged)
            mode=644 if relative.startswith('den/') else 755
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'mkdir -p "{root}/{Path(relative).parent}"\ncp "$share/{staged_name}" "{root}/{relative}"\nchmod {mode} "{root}/{relative}"\nchown root:wheel "{root}/{relative}"\n'
        extra_files+=f'ln -sfn usr/lib "{root}/lib"\nln -sfn usr/bin "{root}/bin"\n'
        artifact=ABI/'out/interp/interp-run';digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
        staged_name=f'{name}-interp-run';shutil.copy2(artifact,results/staged_name)
        extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
        extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/interp-run"\nchmod 755 "$data/Library/RDXNU-P0/interp-run"\nchown root:wheel "$data/Library/RDXNU-P0/interp-run"\n'
        boot=boot.replace('cat "$systemderr"','cat "$systemderr"\nif "$base/interp-run" "$base/interp-root" > /var/tmp/rdxnu-interp.log 2> /var/tmp/rdxnu-interp-stderr.log; then\n    echo XNU_INTERP_NATIVE_PARENT_RESULT=0\nelse\n    echo XNU_INTERP_NATIVE_PARENT_RESULT=$?\nfi\ncat /var/tmp/rdxnu-interp.log\ncat /var/tmp/rdxnu-interp-stderr.log\nexport_logs')
        boot=boot.replace('    if [ -d "$shared" ]; then',
            '    if [ -d "$shared" ]; then\n        for suffix in "" -stderr; do\n            if [ -f "/var/tmp/rdxnu-interp${suffix}.log" ]; then cp "/var/tmp/rdxnu-interp${suffix}.log" "$shared/'+name+'-interp${suffix}.log"; fi\n        done')
    if events:
        verification=json.loads((ABI/'out/events/verification.json').read_text())
        if 'XNU_EVENTS_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux event reference must pass before staging')
        if hashlib.sha256((ABI/'out/events/events-probe').read_bytes()).hexdigest()!=verification['linux_elf_sha256']:
            raise ValueError('Linux event fixture changed')
        for filename in ('events-probe','events-run'):
            artifact=ABI/'out/events'/filename;digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            staged_name=f'{name}-{filename}';shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        boot=boot.replace('"$base/process-run" "$base/process-probe"','"$base/process-run" "$base/process-probe"\n"$base/events-run" "$base/events-probe"')
    if reactor:
        verification=json.loads((ABI/'out/reactor/verification.json').read_text())
        if 'XNU_REACTOR_PERSONALITY_PASS' not in verification.get('linux_reference','') or 'ARCH_SD_EVENT_LOOP_PASS' not in verification.get('sd_event_reference',''):
            raise ValueError('Linux reactor and original libsystemd references must pass')
        if hashlib.sha256((ABI/'out/reactor/reactor-probe').read_bytes()).hexdigest()!=verification['linux_elf_sha256']:
            raise ValueError('Linux reactor fixture changed')
        for filename in ('reactor-probe','reactor-run','sd-event-run'):
            artifact=ABI/'out/reactor'/filename;digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            staged_name=f'{name}-{filename}';shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        root='$data/Library/RDXNU-P0/reactor-root'
        for relative,digest in verification['files'].items():
            artifact=ABI/'out/reactor/rootfs'/relative
            if hashlib.sha256(artifact.read_bytes()).hexdigest()!=digest:raise ValueError(f'reactor root changed: {relative}')
            staged_name=f'{name}-root/{relative}';staged=results/staged_name
            staged.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(artifact,staged)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'mkdir -p "{root}/{Path(relative).parent}"\ncp "$share/{staged_name}" "{root}/{relative}"\nchmod 755 "{root}/{relative}"\nchown root:wheel "{root}/{relative}"\n'
        extra_files+=f'ln -sfn usr/lib "{root}/lib"\n'
        boot=boot.replace('"$base/events-run" "$base/events-probe"','"$base/events-run" "$base/events-probe"\n"$base/reactor-run" "$base/reactor-probe"\nif "$base/sd-event-run" "$base/reactor-root" > /var/tmp/rdxnu-sd-event.log 2> /var/tmp/rdxnu-sd-event-stderr.log; then\n    echo XNU_SD_EVENT_NATIVE_PARENT_RESULT=0\nelse\n    echo XNU_SD_EVENT_NATIVE_PARENT_RESULT=$?\nfi\ncat /var/tmp/rdxnu-sd-event.log\ncat /var/tmp/rdxnu-sd-event-stderr.log\nexport_logs')
        boot=boot.replace('    if [ -d "$shared" ]; then',
            '    if [ -d "$shared" ]; then\n        for suffix in "" -stderr; do\n            if [ -f "/var/tmp/rdxnu-sd-event${suffix}.log" ]; then cp "/var/tmp/rdxnu-sd-event${suffix}.log" "$shared/'+name+'-sd-event${suffix}.log"; fi\n        done')
    if launch:
        verification=json.loads((ABI/'out/launch/verification.json').read_text())
        if 'XNU_LAUNCH_PERSONALITY_PASS' not in verification.get('linux_reference',''):
            raise ValueError('Linux service launch reference must pass')
        artifact=ABI/'out/launch/launch-run';digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
        staged_name=f'{name}-launch-run';shutil.copy2(artifact,results/staged_name)
        extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
        extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/launch-run"\nchmod 755 "$data/Library/RDXNU-P0/launch-run"\nchown root:wheel "$data/Library/RDXNU-P0/launch-run"\n'
        root='$data/Library/RDXNU-P0/launch-root'
        for relative,digest in verification['files'].items():
            artifact=ABI/'out/launch/rootfs'/relative
            if hashlib.sha256(artifact.read_bytes()).hexdigest()!=digest:raise ValueError(f'launch root changed: {relative}')
            staged_name=f'{name}-launch-root/{relative}';staged=results/staged_name
            staged.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(artifact,staged)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'mkdir -p "{root}/{Path(relative).parent}"\ncp "$share/{staged_name}" "{root}/{relative}"\nchmod 755 "{root}/{relative}"\nchown root:wheel "{root}/{relative}"\n'
        extra_files+=f'ln -sfn usr/lib "{root}/lib"\nmkdir -p "{root}/work"\n'
        boot=boot.replace('systemdlog=/var/tmp/rdxnu-systemd-version.log','"$base/launch-run" "$base/launch-root"\nexport_logs\nsystemdlog=/var/tmp/rdxnu-systemd-version.log')
    if subreaper:
        verification=json.loads((ABI/'out/init/verification.json').read_text())
        if not any('XNU_SUBREAPER_PERSONALITY_PASS' in r['output'] for r in verification.get('reference',[])):
            raise ValueError('Linux subreaper reference must pass')
        for filename in ('init-probe','init-run'):
            artifact=ABI/'out/init'/filename;digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            if filename=='init-probe' and digest!=verification['linux_elf_sha256']:
                raise ValueError('init fixture changed')
            staged_name=f'{name}-{filename}';shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        boot=boot.replace('systemdlog=/var/tmp/rdxnu-systemd-version.log','"$base/init-run" "$base/init-probe"\nexport_logs\nsystemdlog=/var/tmp/rdxnu-systemd-version.log')
    if domain:
        verification=json.loads((ABI/'out/init/domain-verification.json').read_text())
        if not any('LINUX_DOMAIN_LIFECYCLE_PASS' in r['output'] for r in verification.get('reference',[])):
            raise ValueError('Linux domain lifecycle reference must pass')
        for filename,key in (('domain-probe','linux_elf_sha256'),('domain-run','native_supervisor_sha256')):
            artifact=ABI/'out/init'/filename;digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            if digest!=verification[key]:raise ValueError('domain fixture changed')
            staged_name=f'{name}-{filename}';shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        if hashlib.sha256((ABI/'out/init/init-probe').read_bytes()).hexdigest()!=verification['subreaper_elf_sha256']:
            raise ValueError('nested domain subreaper fixture changed')
        boot=boot.replace('systemdlog=/var/tmp/rdxnu-systemd-version.log','"$base/domain-run" "$base/domain-probe" "$base/init-probe"\nexport_logs\nsystemdlog=/var/tmp/rdxnu-systemd-version.log')
    if pid:
        verification=json.loads((ABI/'out/pid/verification.json').read_text())
        if not any('LINUX_INIT_LIFECYCLE_PASS' in r['output'] for r in verification.get('reference',[])):
            raise ValueError('Linux PID lifecycle reference must pass')
        for filename,key in (('pid-probe','linux_elf_sha256'),('pid-run','native_supervisor_sha256'),('pid-manager-run','native_manager_supervisor_sha256')):
            artifact=ABI/'out/pid'/filename;digest=hashlib.sha256(artifact.read_bytes()).hexdigest()
            if digest!=verification[key]:raise ValueError('PID fixture changed')
            staged_name=f'{name}-{filename}';shutil.copy2(artifact,results/staged_name)
            extra_files+=f'[ "$("$directory/sha256" "$share/{staged_name}")" = {digest} ] || exit 1\n'
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
            if filename=='pid-probe':
                extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/interp-root/usr/bin/pid-probe"\nchmod 755 "$data/Library/RDXNU-P0/interp-root/usr/bin/pid-probe"\nchown root:wheel "$data/Library/RDXNU-P0/interp-root/usr/bin/pid-probe"\n'
        if hashlib.sha256((ABI/'out/init/init-probe').read_bytes()).hexdigest()!=verification['init_lifecycle_elf_sha256']:
            raise ValueError('PID init lifecycle fixture changed')
        boot=boot.replace('systemdlog=/var/tmp/rdxnu-systemd-version.log','"$base/pid-run" "$base/pid-probe" "$base/init-probe"\nexport_logs\nsystemdlog=/var/tmp/rdxnu-systemd-version.log')
        boot=boot.replace('"$base/pid-run" "$base/pid-probe" "$base/init-probe"', '''"$base/pid-run" "$base/pid-probe" "$base/init-probe"
if "$base/pid-manager-run" "$base/interp-root" > /var/tmp/rdxnu-pid1-manager.log 2>&1; then
    echo XNU_PID1_MANAGER_SUPERVISOR_RESULT=0
else
    echo XNU_PID1_MANAGER_SUPERVISOR_RESULT=$?
fi
cat /var/tmp/rdxnu-pid1-manager.log''')
        boot=boot.replace('    if [ -d "$shared" ]; then',
            '    if [ -d "$shared" ]; then\n        if [ -f /var/tmp/rdxnu-pid1-manager.log ]; then cp /var/tmp/rdxnu-pid1-manager.log "$shared/'+name+'-pid1-manager.log"; fi')
    if startup:
        # A leftover directory is not proof the host share is mounted.
        old_mount='''    shared='/Volumes/My Shared Files/results'
    if [ ! -d "$shared" ]; then
        mkdir -p /var/tmp/rdxnu-results
        /sbin/mount_virtiofs com.apple.virtio-fs.automount /var/tmp/rdxnu-results || true
        shared=/var/tmp/rdxnu-results/results
    fi'''
        new_mount=r'''    shared_root=$(/sbin/mount | /usr/bin/sed -n 's/^.* on \(.*\) (AppleVirtIOFS.*$/\1/p' | /usr/bin/head -n 1)
    if [ -z "$shared_root" ]; then
        mkdir -p /private/var/tmp/rdxnu-results
        /sbin/mount_virtiofs com.apple.virtio-fs.automount /private/var/tmp/rdxnu-results || return 0
        shared_root=/private/var/tmp/rdxnu-results
    fi
    shared="$shared_root/results"
    [ -d "$shared" ] || shared="$shared_root"'''
        if boot.count(old_mount)!=1:raise ValueError('startup share mount anchor changed')
        boot=boot.replace(old_mount,new_mount)
        # Export identity and each finished gate even if a later kernel call hangs.
        boot=boot.replace('trap export_logs EXIT\n', 'trap export_logs EXIT\n: > /var/tmp/rdxnu-systemd-version.log\n: > /var/tmp/rdxnu-systemd-version-stderr.log\n')
        boot=boot.replace('sysctl kern.uuid kern.kernelcacheuuid kern.bootargs\n',
                          'sysctl kern.uuid kern.kernelcacheuuid kern.bootargs\nexport_logs\n')
        gates=('"$base/probe" --expect-kernel',
               '"$base/elf-run-probe" "$base/elf-probe"',
               '"$base/run-arch" "$base/arch-ld.so" --help',
               '"$base/run-pty" "$base/read-probe"',
               '"$base/memory-run" "$base/memory-probe"',
               '"$base/filemap-run" "$base/filemap-probe"',
               '"$base/files-run" "$base/files-probe"',
               '"$base/startup-run" "$base/startup-probe"')
        if paths:gates+=('"$base/paths-run" "$base/paths-probe"',)
        if process:gates+=('"$base/process-run" "$base/process-probe"',)
        if events:gates+=('"$base/events-run" "$base/events-probe"',)
        if reactor:gates+=('"$base/reactor-run" "$base/reactor-probe"',)
        for gate in gates:
            if boot.count(gate)!=1:raise ValueError(f'missing/duplicate startup log gate: {gate}')
            boot=boot.replace(gate,gate+'\nexport_logs')
        if process:
            boot=boot.replace('"$base/process-run" "$base/process-probe"','"$base/process-run" "$base/process-probe" "$base/systemd/usr/lib/ld-linux-aarch64.so.1" "$base/systemd/usr/lib" "$base/arch-printf"')
    if mounts:
        boot=boot.replace('    shared_root=$(/sbin/mount', '    if [ -z "${shared_root:-}" ]; then shared_root=$(/sbin/mount')
        boot=boot.replace("/usr/bin/head -n 1)", "/usr/bin/head -n 1); fi")
        check=json.loads((ABI/'out/mounts/verification.json').read_text())
        for filename,key in (('mounts-probe','linux_elf_sha256'),('mounts-run','native_supervisor_sha256')):
            source=ABI/'out/mounts'/filename
            if hashlib.sha256(source.read_bytes()).hexdigest()!=check[key]:raise ValueError('mount fixture changed')
            staged_name=f'{name}-{filename}';shutil.copy2(source,results/staged_name)
            extra_files+=f'cp "$share/{staged_name}" "$data/Library/RDXNU-P0/{filename}"\nchmod 755 "$data/Library/RDXNU-P0/{filename}"\nchown root:wheel "$data/Library/RDXNU-P0/{filename}"\n'
        boot=boot.replace('if "$base/pid-manager-run"', '"$base/mounts-run" "$base/mounts-probe" > "$shared/'+name+'-mounts-live.log" 2>&1 & mounts_child=$!\nwhile kill -0 "$mounts_child" 2>/dev/null; do export_logs; sleep 1; done\nif wait "$mounts_child"; then echo XNU_MOUNTS_RESULT=0; else echo XNU_MOUNTS_RESULT=$?; fi\ncat "$shared/'+name+'-mounts-live.log"\nexport_logs\nif "$base/pid-manager-run"')
        boot=boot.replace('cat /var/tmp/rdxnu-pid1-manager.log', 'cat /var/tmp/rdxnu-pid1-manager.log\n/usr/sbin/sysctl -n kern.rdxnu_mount_errors > "$shared/'+name+'-mount-errors.log"\ncat "$shared/'+name+'-mount-errors.log"')
        boot=boot.replace('"$base/pid-run" "$base/pid-probe" "$base/init-probe"', '"$base/pid-run" "$base/pid-probe" "$base/init-probe"\nexport_logs')
    if process:
        boot=boot.replace('trap export_logs EXIT\n','trap export_logs EXIT\n: > /var/tmp/rdxnu-systemd-manager-attempt.log\n')
        boot=boot.replace('cat "$systemderr"',            'cat "$systemderr"\nmanagerlog=/var/tmp/rdxnu-systemd-manager-attempt.log\n'
            'if "$base/run-arch" "$base/systemd/usr/lib/ld-linux-aarch64.so.1" --inhibit-cache --library-path "$base/systemd/usr/lib/systemd:$base/systemd/usr/lib" "$base/systemd/usr/lib/systemd/systemd" --user --log-target=console --log-level=debug > "$managerlog" 2>&1; then\n'
            '    managerresult=0\nelse\n    managerresult=$?\nfi\n'
            'echo XNU_MANAGER_ATTEMPT_NATIVE_PARENT_RESULT=$managerresult\nexport_logs')
        boot=boot.replace('    if [ -d "$shared" ]; then',
            '    if [ -d "$shared" ]; then\n        if [ -f /var/tmp/rdxnu-systemd-manager-attempt.log ]; then cp /var/tmp/rdxnu-systemd-manager-attempt.log "$shared/'+name+'-manager-attempt.log"; fi')
    if process:
        boot=boot.replace('"$base/display-output" /bin/cat "$systemdlog"',
            'tail -n 18 "$log" > /var/tmp/rdxnu-process-console.log\n"$base/display-output" /bin/cat /var/tmp/rdxnu-process-console.log')
    boot = boot.replace('terminal.log', f'{name}.log').replace('terminal-boot.log', f'{name}-boot.log')
    boot = boot.replace('rdxnu-terminal-display.log', f'rdxnu-{name}-display.log')
    boot = boot.replace('"$shared/terminal-display.log"', f'"$shared/{name}-display.log"')
    if defer_boot_tests:
        guard='case "$(uname -v)" in *DEVELOPMENT_ARM64_VMAPPLE*) ;; *) exit 1 ;; esac'
        if boot.count(guard)!=1:raise ValueError('missing iteration boot identity guard')
        boot=boot.replace(guard,guard+'\nif [ "${2:-}" = --defer-tests ]; then echo XNU_ITERATION_READY; export_logs; exit 0; fi',1)
    (results / f'{name}-boot.sh').write_text(boot)
    job = dict(Label='org.rdxnu.archloader', RunAtLoad=True,
               ProgramArguments=['/bin/sh', f'/Library/RDXNU-P0/{name}-boot.sh', report['kernel_uuid']]+(['--defer-tests'] if defer_boot_tests else []),
               StandardOutPath=f'/var/tmp/rdxnu-{name}-launchd.log', StandardErrorPath=f'/var/tmp/rdxnu-{name}-launchd.log')
    (results / f'{name}-job.plist').write_bytes(plistlib.dumps(job))
    bootargs = '-v rdxnu_linux_probe=1 rdxnu_linux_elf=1 rdxnu_linux_console=1'
    if core: bootargs += ' rdxnu_linux_core=1 rdxnu_linux_core_trace=1'
    bootargs += ' -unsafe_kernel_text keepsyms=1 debug=0x108 serial=3'
    if hid_server:bootargs += ' amfi_get_out_of_my_way=1'
    recovery = '''#!/bin/sh
set -eu
[ "$(sysctl -n kern.hv_vmm_present)" = 1 ] || exit 1
case "$(uname -v)" in *ARM64_VMAPPLE*) ;; *) exit 1 ;; esac
[ "$(id -u)" = 0 ] || exit 1
[ "$1" = configure ] || exit 2
volume='/Volumes/Macintosh HD'
data=/Volumes/Data
share='/Volumes/My Shared Files/results'
[ "$(/usr/libexec/PlistBuddy -c 'Print :ProductBuildVersion' "$volume/System/Library/CoreServices/SystemVersion.plist")" = 25G342 ] || exit 1
[ -f "$data/Library/RDXNU-P0/probe" ] || exit 1
directory=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ "$("$directory/sha256" "$share/@NAME@.kc")" = @SHA@ ] || exit 1
@EXTRAFILES@
cp "$share/@NAME@-boot.sh" "$data/Library/RDXNU-P0/@NAME@-boot.sh"
chmod 755 "$data/Library/RDXNU-P0/@NAME@-boot.sh"
cp "$share/@NAME@-job.plist" "$data/Library/LaunchDaemons/org.rdxnu.archloader.plist"
chmod 644 "$data/Library/LaunchDaemons/org.rdxnu.archloader.plist"
chown root:wheel "$data/Library/RDXNU-P0/@NAME@-boot.sh" "$data/Library/LaunchDaemons/org.rdxnu.archloader.plist"
plutil -lint "$data/Library/LaunchDaemons/org.rdxnu.archloader.plist"
kmutil configure-boot --compress -v "$volume" -c "$share/@NAME@.kc"
nvram '40a0ddd2-77f8-4392-b4a3-1e7304206516:boot-args=@BOOTARGS@'
echo VM_CUSTOM_BOOT_CONFIGURED
'''.replace('@NAME@', name).replace('@SHA@', report['sha256']).replace('@BOOTARGS@', bootargs).replace('@EXTRAFILES@',extra_files)
    (results / f'{name}-recovery.sh').write_text(recovery)
    installer = '''#!/bin/sh
set -eu
[ "$(sysctl -n kern.hv_vmm_present)" = 1 ] || exit 1
base=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -p /tmp/rdxnu
cp /Volumes/RDXNU-VM/sha256 /tmp/rdxnu/
cp "$base/@NAME@-recovery.sh" /tmp/rdxnu/recovery.sh
exec /Volumes/RDXNU-VM/boot-auth "$@"
'''.replace('@NAME@', name)
    (results / f'{name}-install.sh').write_text(installer)
    staged = dict(report, installed_by_this_script=False,boot_tests_deferred=defer_boot_tests,vm_hid_server_development_policy=hid_server,amfi_development_bootarg=hid_server)
    (results / f'{name}-staged.json').write_text(json.dumps(staged, indent=2) + '\n')
    if mounts:
        receipt = OUT / 'staged' / report['kernel_uuid'].lower()
        receipt.mkdir(parents=True, exist_ok=True)
        (receipt / 'build-result.json').write_text(json.dumps(build, indent=2) + '\n')
        (receipt / 'collection-result.json').write_text(json.dumps(report, indent=2) + '\n')
    return {'name': name, 'kernel_uuid': report['kernel_uuid'], 'sha256': report['sha256']}


def main(kind='core',vm_agent=False,hid_server=False,defer_boot_tests=False):
    if defer_boot_tests and (kind!='mounts' or not vm_agent):raise ValueError('--defer-boot-tests requires mounts --with-vm-agent')
    if hid_server and (kind!='mounts' or not vm_agent):raise ValueError('--with-vm-hid-server requires mounts --with-vm-agent')
    if vm_agent and kind!='mounts':raise ValueError('--with-vm-agent requires mounts')
    # Verify/stage rollback first. The original working collection stays intact.
    rollback = stage('core-rollback', OUT / BASELINE, False)
    if kind == 'core':
        candidate = stage('core', OUT / (BASELINE + '-linux-core'), core=True)
    elif kind == 'memory':
        candidate = stage('memory', OUT / (BASELINE + '-memory'), memory=True)
    elif kind == 'filemap':
        candidate = stage('filemap', OUT / (BASELINE + '-memory-filemap'), memory=True, filemap=True)
    elif kind == 'files':
        candidate = stage('files', OUT / (BASELINE + '-memory-filemap-files'), memory=True, filemap=True, files=True)
    elif kind == 'launch':
        candidate = stage('launch', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events-reactor-launch'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True, reactor=True, launch=True)
    elif kind == 'subreaper':
        candidate = stage('subreaper', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events-reactor-launch-subreaper'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True, reactor=True, launch=True, subreaper=True)
    elif kind == 'domain':
        candidate = stage('domain', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events-reactor-launch-subreaper-domain'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True, reactor=True, launch=True, subreaper=True, domain=True)
    elif kind == 'mounts':
        candidate = stage('mounts', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events-reactor-launch-subreaper-domain-pid-mounts'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True, reactor=True, launch=True, subreaper=True, domain=True, pid=True, mounts=True,vm_agent=vm_agent,hid_server=hid_server,defer_boot_tests=defer_boot_tests)
    elif kind == 'pid':
        candidate = stage('pid', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events-reactor-launch-subreaper-domain-pid'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True, reactor=True, launch=True, subreaper=True, domain=True, pid=True)
    elif kind == 'reactor':
        candidate = stage('reactor', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events-reactor'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True, reactor=True)
    elif kind == 'events':
        candidate = stage('events', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp-events'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True, events=True)
    elif kind == 'interp':
        candidate = stage('interp', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process-interp'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True, interp=True)
    elif kind == 'process':
        candidate = stage('process', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths-process'), memory=True, filemap=True, files=True, startup=True, paths=True, process=True)
    elif kind == 'paths':
        candidate = stage('paths', OUT / (BASELINE + '-memory-filemap-files-startup-kdk-bridge-paths'), memory=True, filemap=True, files=True, startup=True, paths=True)
    elif kind == 'startup':
        candidate = stage('startup', OUT / (BASELINE + '-memory-filemap-files-startup'), memory=True, filemap=True, files=True, startup=True)
    elif kind in ('startup-stock','startup-source-control','startup-kdk-bridge'):
        suffix=kind.removeprefix('startup-')
        candidate = stage(kind, OUT / (BASELINE + '-memory-filemap-files-startup-' + suffix), memory=True, filemap=True, files=True, startup=True)
    else:
        raise ValueError('unknown VM test variant')
    print(json.dumps({'rollback': rollback, 'candidate': candidate}, indent=2))


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kind',choices=('core','memory','filemap','files','paths','process','interp','events','reactor','launch','subreaper','domain','pid','mounts','startup','startup-stock','startup-source-control','startup-kdk-bridge'))
    parser.add_argument('--with-vm-agent',action='store_true',help='Enable native test commands over virtio sockets in the disposable mount VM')
    parser.add_argument('--with-vm-hid-server',action='store_true',help='Disposable VM only: AMFI development policy for the entitled standalone HID event server')
    parser.add_argument('--defer-boot-tests',action='store_true',help='Iteration only: boot the VM agent and run the full staged test script explicitly before qualification')
    args=parser.parse_args();main(args.kind,args.with_vm_agent,args.with_vm_hid_server,args.defer_boot_tests)
