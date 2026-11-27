#!/usr/bin/env python3
"""Run original Arch Bash on Linux-created PTYs in the verified VM root."""
import argparse,hashlib,json,os,shutil,subprocess
from vm_volume import ABI,MANIFEST,TARGET,container,verify,rpc,volume_lock,ensure_root_idle
OUT=ABI/'out/terminal'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--job-control',action='store_true');args=parser.parse_args()
    ensure_root_idle()
    volume=json.loads(MANIFEST.read_text());verify(volume,container())
    root=json.loads((ABI/'out/installer/vm-root.json').read_text())
    if root.get('volume_uuid')!=volume['volume_uuid'] or not root.get('native_apfs_root_deployed'):raise ValueError('root deployment is not verified')
    fixture=json.loads((OUT/'session-verification.json').read_text())
    if not fixture['linux_reference_pass']:raise ValueError('Linux reference required')
    shared=ABI/'out/vmapple/results';hashes={}
    for source,remote,key in [(OUT/('session-jobs' if args.job_control else 'session-probe'),TARGET+'/usr/bin/rdxnu-tty-session','linux_job_control_elf_sha256' if args.job_control else 'linux_session_elf_sha256'),(OUT/'session-run','/Library/RDXNU-P0/arch-tty-session-run','native_supervisor_sha256')]:
        expected=fixture[key]
        if digest(source)!=expected:raise ValueError('diagnostic fixture changed: '+str(source))
        copied=shared/('tty-'+expected[:16]+'-'+source.name);shutil.copy2(source,copied)
        path='/Volumes/My Shared Files/results/'+copied.name
        if rpc('/usr/bin/shasum','-a','256',path).decode().split()[0]!=expected:raise ValueError('VM shared fixture changed')
        verify(volume,container());rpc('/bin/cp',path,remote);rpc('/bin/chmod','755',remote);rpc('/usr/sbin/chown','root:wheel',remote);hashes[remote]=expected
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
    result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/arch-tty-session-run',TARGET],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=45)
    prefix='vm-arch-jobs' if args.job_control else 'vm-arch-tty';stdout=OUT/(prefix+'-stdout.log');stderr=OUT/(prefix+'-stderr.log');stdout.write_bytes(result.stdout);stderr.write_bytes(result.stderr)
    marker=b'ARCH_TTY_JOB_CONTROL_CORE_PASS\n' if args.job_control else b'ARCH_PTY_SHELL_CORE_PASS\n'
    passed=result.returncode==0 and result.stdout.count(marker)==1 and result.stdout.count(b'TTY_SESSION_MOUNT_CLEANUP_PASS\n')==1
    report=dict(kernel_uuid=uuid,volume_uuid=volume['volume_uuid'],archive_sha256=root['archive_sha256'],fixture_sha256=hashes,supervisor_status=result.returncode,native_arch_pty_shell_core_pass=passed,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_job_control_pass=False,physical_keyboard_input_pass=False,full_init_boot_pass=False,scope='Original Arch interactive Bash, Linux-created devpts, terminal attachment, pipeline, external command and exit status; bounded scripted PTY input. Ctrl-C, stop/continue, keyboard and display are separate gates.')
    report['native_arch_job_control_core_pass']=passed if args.job_control else False
    report['native_arch_pty_shell_core_pass']=passed if not args.job_control else False
    report['scope']='Original Arch Bash foreground cat: PTY Ctrl-Z stop, fg/SIGCONT, Ctrl-C interrupt and shell survival' if args.job_control else report['scope']
    (OUT/(prefix+'-diagnostic.json')).write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(result.stdout.decode(errors='replace'));print(result.stderr.decode(errors='replace'))
    if not passed:raise SystemExit(1)
if __name__=='__main__':
    with volume_lock():main()
