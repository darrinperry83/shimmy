#!/usr/bin/env python3
"""Start/stop the native display+HID console on the verified disposable VM root.

The launch job lives outside LaunchDaemons: this is an explicit development
session, not an unverified persistent boot profile or a full init boot claim.
"""
import argparse,hashlib,json,os,plistlib,shutil,subprocess,time
from vm_volume import ABI,MANIFEST,TARGET,container,verify,rpc,volume_lock
LABEL='org.rdxnu.tty-console'
OUT=ABI/'out/terminal'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def call(*args):
    env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
    return subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80',*args],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=15)
def status():
    r=call('/bin/launchctl','print','system/'+LABEL)
    return r.stdout.decode(errors='replace') if not r.returncode else ''
def deploy(source,remote):
    expected=digest(source);shared=ABI/'out/vmapple/results'/('console-'+expected[:16]+'-'+source.name);shutil.copy2(source,shared)
    path='/Volumes/My Shared Files/results/'+shared.name
    if rpc('/usr/bin/shasum','-a','256',path).decode().split()[0]!=expected:raise ValueError('VM artifact changed')
    rpc('/bin/cp',path,remote);rpc('/usr/sbin/chown','root:wheel',remote);return expected

def main():
    parser=argparse.ArgumentParser(description=__doc__);group=parser.add_mutually_exclusive_group();group.add_argument('--start',action='store_true');group.add_argument('--stop',action='store_true');args=parser.parse_args()
    if args.stop:
        if status():rpc('/bin/launchctl','bootout','system/'+LABEL)
        print('VM console stopped');return
    if not args.start:print(status() or 'VM console is not loaded');return
    if 'state = running' in status():raise ValueError('console is already running; stop it before replacing artifacts')
    bootargs=rpc('/usr/sbin/sysctl','-n','kern.bootargs').decode()
    if 'amfi_get_out_of_my_way=1' not in bootargs:raise ValueError('the entitled VM-only HID prototype requires the explicit --with-vm-hid-server development boot profile')
    volume=json.loads(MANIFEST.read_text());verify(volume,container())
    root=json.loads((ABI/'out/installer/vm-root.json').read_text())
    if not root.get('native_apfs_root_deployed') or root['volume_uuid']!=volume['volume_uuid']:raise ValueError('installer root is not verified')
    fixture=json.loads((OUT/'session-verification.json').read_text())
    if not fixture['linux_reference_pass']:raise ValueError('Linux shell reference required')
    hashes={}
    for source,remote,key in [(OUT/'session-live',TARGET+'/usr/bin/rdxnu-tty-live','linux_live_session_elf_sha256'),(OUT/'tty-console','/Library/RDXNU-P0/tty-console','native_console_sha256')]:
        if digest(source)!=fixture[key]:raise ValueError('fixture changed: '+str(source))
        hashes[remote]=deploy(source,remote);rpc('/bin/chmod','755',remote)
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    wrapper=OUT/'tty-console-start.sh';wrapper.write_text('#!/bin/sh\nset -eu\n[ "$(sysctl -n kern.uuid)" = "'+uuid+'" ] || exit 78\nexec /Library/RDXNU-P0/tty-console '+TARGET+' '+volume['volume_uuid']+'\n')
    deploy(wrapper,'/Library/RDXNU-P0/tty-console-start.sh');rpc('/bin/chmod','755','/Library/RDXNU-P0/tty-console-start.sh')
    job=OUT/'tty-console.plist';job.write_bytes(plistlib.dumps(dict(Label=LABEL,MachServices={'com.apple.iohideventsystem':{'ResetAtClose':True}},ProgramArguments=['/bin/sh','/Library/RDXNU-P0/tty-console-start.sh'],RunAtLoad=True,KeepAlive=False,StandardOutPath='/var/tmp/rdxnu-tty-console.log',StandardErrorPath='/var/tmp/rdxnu-tty-console.log')))
    deploy(job,'/Library/RDXNU-P0/tty-console.plist');rpc('/bin/chmod','644','/Library/RDXNU-P0/tty-console.plist')
    if status():rpc('/bin/launchctl','bootout','system/'+LABEL)
    empty=OUT/'empty-console.log';empty.write_bytes(b'');deploy(empty,'/var/tmp/rdxnu-tty-console.log');rpc('/bin/chmod','600','/var/tmp/rdxnu-tty-console.log')
    # The disabled stock job otherwise retains this service name. The console
    # supplies only the HID event server; no WindowServer code is launched.
    call('/bin/launchctl','bootout','system/com.apple.WindowServer')
    rpc('/bin/launchctl','bootstrap','system','/Library/RDXNU-P0/tty-console.plist')
    log='';state=''
    for attempt in range(8):
        log=rpc('/bin/cat','/var/tmp/rdxnu-tty-console.log').decode(errors='replace');state=status()
        if 'TTY_CONSOLE_DISPLAY_READY' in log and 'rdxnu-arch# ' in log:break
        if 'state = running' not in state:break
        time.sleep(1)
    ready='TTY_CONSOLE_DISPLAY_READY' in log and 'rdxnu-arch# ' in log and 'state = running' in state
    (OUT/'vm-console.log').write_text(log)
    report=dict(kernel_uuid=uuid,volume_uuid=volume['volume_uuid'],fixture_sha256=hashes,console_started=ready,amfi_development_policy=True,standalone_hid_service=True,typed_keyboard_input_pass=False,full_job_control_pass=False,full_init_boot_pass=False)
    (OUT/'vm-console-start.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(log)
    if not ready:raise SystemExit(1)
if __name__=='__main__':
    with volume_lock():main()
