#!/usr/bin/env python3
"""Bounded original-systemd diagnostic on the verified VM APFS installer root."""
import argparse,hashlib,json,os,shutil,subprocess,re,time
from vm_volume import ABI,MANIFEST,TARGET,container,verify,rpc,volume_lock,ensure_root_idle,prepare_resolver_loopback
OUT=ABI/'out/installer'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main(capture_console=False,cmdline=None):
    ensure_root_idle()
    volume=json.loads(MANIFEST.read_text());verify(volume,container())
    root=json.loads((OUT/'vm-root.json').read_text())
    if root.get('volume_uuid')!=volume['volume_uuid'] or not root.get('native_apfs_root_deployed'):raise ValueError('root deployment is not verified')
    fixture=json.loads((ABI/'out/pid/verification.json').read_text());shared=ABI/'out/vmapple/results'
    hashes={}
    for source,remote,key in [(ABI/'out/pid/pid-probe',TARGET+'/usr/bin/pid-probe','linux_elf_sha256'),(ABI/'out/pid/pid-manager-run','/Library/RDXNU-P0/fullroot-manager-run','native_manager_supervisor_sha256')]:
        expected=fixture[key]
        if digest(source)!=expected:raise ValueError('diagnostic fixture changed')
        copied=shared/('fullroot-'+expected[:16]+'-'+source.name);shutil.copy2(source,copied)
        path='/Volumes/My Shared Files/results/'+copied.name
        if rpc('/usr/bin/shasum','-a','256',path).decode().split()[0]!=expected:raise ValueError('VM shared fixture changed')
        verify(volume,container());rpc('/bin/cp',path,remote);rpc('/bin/chmod','755',remote);rpc('/usr/sbin/chown','root:wheel',remote)
        hashes[remote]=expected
    prepare_resolver_loopback()
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
    command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/fullroot-manager-run',TARGET]+(['console'] if capture_console else [])+([cmdline] if cmdline is not None else [])
    observed_cmdline=None
    with subprocess.Popen(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE) as child:
        try:
            if cmdline is not None:
                for attempt in range(10):
                    try:observed_cmdline=rpc('/bin/cat',TARGET+'/proc/cmdline');break
                    except RuntimeError:
                        if child.poll() is not None:break
                        time.sleep(.2)
            output,errors=child.communicate(timeout=45)
        except BaseException:
            child.kill();child.communicate();raise
        result=subprocess.CompletedProcess(command,child.returncode,output,errors)
    stdout=OUT/'vm-systemd-stdout.log';stderr=OUT/'vm-systemd-stderr.log';stdout.write_bytes(result.stdout);stderr.write_bytes(result.stderr)
    report=dict(kernel_uuid=uuid,volume_uuid=volume['volume_uuid'],archive_sha256=root['archive_sha256'],fixture_sha256=hashes,supervisor_status=result.returncode,linux_entry_reached=b'LINUX_PID1_MANAGER_ENTRY_PASS' in result.stdout,diagnostic_cleanup_pass=b'PID1_MANAGER_MOUNT_CLEANUP_PASS' in result.stdout,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_init_boot_pass=False,installer_pass=False,scope='Bounded original systemd attempt; diagnostic process identity/lifecycle and runtime filesystem failures only. No unit-boot success inferred from entry or timeout.')
    report['linux_cmdline_sha256']=hashlib.sha256(cmdline.encode()).hexdigest() if cmdline is not None else None
    report['linux_cmdline_observed_pass']=(observed_cmdline==(cmdline+'\n').encode()) if cmdline is not None else None
    report['console_capture_requested']=capture_console
    report['native_console_reopen_observed']=capture_console and b'0.1.0-rdxnu' in result.stdout and b'PID1_MANAGER_NATIVE_CONSOLE_CAPTURE_PASS' in result.stdout
    mounts={path.decode('ascii'):kind.decode('ascii') for path,kind in
            re.findall(rb'^PID1_MANAGER_RUNTIME_MOUNT path=(/[a-z/]+) type=([a-z]+) ',result.stdout,re.M)}
    report['observed_runtime_mounts']=mounts
    report['native_runtime_mount_subset_pass']=all(mounts.get(path)==kind for path,kind in {'/proc':'rdprocfs','/sys':'rdsysfs','/run':'tmpfs','/dev/shm':'tmpfs'}.items())
    (OUT/'vm-systemd-diagnostic.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(result.stdout.decode(errors='replace'));print(result.stderr.decode(errors='replace'))
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument("--console",action="store_true");parser.add_argument("--cmdline");args=parser.parse_args()
    if args.cmdline is not None and not args.console:parser.error("--cmdline requires --console")
    with volume_lock():main(args.console,args.cmdline)
