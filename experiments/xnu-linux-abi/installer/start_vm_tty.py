#!/usr/bin/env python3
"""Start/stop the native display+HID console on the verified disposable VM root.

The launch job lives outside LaunchDaemons: this is an explicit development
session, not an unverified persistent boot profile or a full init boot claim.
"""
import argparse,hashlib,json,os,plistlib,re,shlex,shutil,subprocess,time
from vm_volume import ABI,MANIFEST,TARGET,SYSTEM_MANIFEST,SYSTEM_NAME,SYSTEM_TARGET,container,verify,rpc,volume_lock,ensure_root_idle,prepare_resolver_loopback,trial_slot,trial_volume
LABEL='org.rdxnu.tty-console'
OUT=ABI/'out/terminal'
GATE=OUT/'console-spawn-gate.json'
def restore_gate():
    if not GATE.exists():return
    record=json.loads(GATE.read_text())
    if rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()!=record['kernel_uuid']:raise ValueError('console gate belongs to another kernel boot; inspect before restoring')
    if int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_domains_live')):raise ValueError('Linux domain still active; refusing to change spawn policy')
    rpc('/usr/sbin/sysctl','kern.rdxnu_linux_vfork='+str(record['previous_value']));GATE.unlink()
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
    parser=argparse.ArgumentParser(description=__doc__);group=parser.add_mutually_exclusive_group();group.add_argument('--start',action='store_true');group.add_argument('--stop',action='store_true');parser.add_argument('--systemd',action='store_true',help='use original systemd/getty/login over a native PTY (experimental spawn)')
    parser.add_argument('--network-interface',help='assign one native VM interface to the systemd domain')
    parser.add_argument('--installed',action='store_true',help='boot the verified installed Arch volume')
    trials=parser.add_mutually_exclusive_group()
    trials.add_argument('--trial',action='store_true',help='boot the installed recovery trial volume')
    trials.add_argument('--trial-slot',type=trial_slot,help='boot a named recovery trial')
    args=parser.parse_args()
    use_trial=args.trial or args.trial_slot is not None
    if use_trial and not args.installed:
        parser.error('trial selection requires --installed')
    if args.installed and not (args.start and args.systemd):
        parser.error('--installed requires --start --systemd')
    network=args.network_interface
    if network is not None and (not args.start or not args.systemd or
            not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.-]{0,14}',network)):
        parser.error('--network-interface requires --start --systemd and a native interface name')
    if args.stop:
        if status():rpc('/bin/launchctl','bootout','system/'+LABEL)
        for attempt in range(30):
            if not int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_domains_live')):break
            time.sleep(.1)
        restore_gate()
        print('VM console stopped');return
    if not args.start:print(status() or 'VM console is not loaded');return
    if 'state = running' in status():raise ValueError('console is already running; stop it before replacing artifacts')
    ensure_root_idle();restore_gate()
    bootargs=rpc('/usr/sbin/sysctl','-n','kern.bootargs').decode()
    if 'amfi_get_out_of_my_way=1' not in bootargs:raise ValueError('the entitled VM-only HID prototype requires the explicit --with-vm-hid-server development boot profile')
    target=SYSTEM_TARGET if args.installed else TARGET
    manifest,name=trial_volume(args.trial_slot) if use_trial else (SYSTEM_MANIFEST,SYSTEM_NAME) if args.installed else (MANIFEST,None)
    volume=json.loads(manifest.read_text())
    if args.installed:
        verify(volume,container(),name=name,target=target)
        if volume.get('install_state')!='configured' or volume['volume_uuid']==json.loads(MANIFEST.read_text())['volume_uuid']:
            raise ValueError('installed root is not verified')
    else:
        verify(volume,container())
        root=json.loads((ABI/'out/installer/vm-root.json').read_text())
        if not root.get('native_apfs_root_deployed') or root['volume_uuid']!=volume['volume_uuid']:raise ValueError('installer root is not verified')
    fixture=json.loads((OUT/'session-verification.json').read_text())
    if not fixture['linux_reference_pass']:raise ValueError('Linux shell reference required')
    hashes={}
    binaries=[(OUT/'tty-console','/Library/RDXNU-P0/tty-console','native_console_sha256')]
    if not args.installed:
        binaries.insert(0,(OUT/'session-live',target+'/usr/bin/rdxnu-tty-live','linux_live_session_elf_sha256'))
    for source,remote,key in binaries:
        if digest(source)!=fixture[key]:raise ValueError('fixture changed: '+str(source))
        hashes[remote]=deploy(source,remote);rpc('/bin/chmod','755',remote)
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    console=['/Library/RDXNU-P0/tty-console',target,volume['volume_uuid']]
    if args.systemd:console.append('--systemd')
    if network is not None:console.extend(['--network-interface',network])
    wrapper=OUT/'tty-console-start.sh'
    wrapper.write_text('#!/bin/sh\nset -eu\n[ "$(sysctl -n kern.uuid)" = "'+uuid+'" ] || exit 78\nexec '+shlex.join(console)+'\n')
    deploy(wrapper,'/Library/RDXNU-P0/tty-console-start.sh');rpc('/bin/chmod','755','/Library/RDXNU-P0/tty-console-start.sh')
    job=OUT/'tty-console.plist';job.write_bytes(plistlib.dumps(dict(Label=LABEL,MachServices={'com.apple.iohideventsystem':{'ResetAtClose':True}},ProgramArguments=['/bin/sh','/Library/RDXNU-P0/tty-console-start.sh'],RunAtLoad=True,KeepAlive=False,StandardOutPath='/var/tmp/rdxnu-tty-console.log',StandardErrorPath='/var/tmp/rdxnu-tty-console.log')))
    deploy(job,'/Library/RDXNU-P0/tty-console.plist');rpc('/bin/chmod','644','/Library/RDXNU-P0/tty-console.plist')
    if status():rpc('/bin/launchctl','bootout','system/'+LABEL)
    empty=OUT/'empty-console.log';empty.write_bytes(b'');deploy(empty,'/var/tmp/rdxnu-tty-console.log');rpc('/bin/chmod','600','/var/tmp/rdxnu-tty-console.log')
    # The disabled stock job otherwise retains this service name. The console
    # supplies only the HID event server; no WindowServer code is launched.
    call('/bin/launchctl','bootout','system/com.apple.WindowServer')
    if args.systemd:
        prepare_resolver_loopback()
        previous=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork'))
        if previous not in (0,1):raise ValueError('unexpected spawn gate')
        GATE.write_text(json.dumps(dict(kernel_uuid=uuid,previous_value=previous))+'\n')
        rpc('/usr/sbin/sysctl','kern.rdxnu_linux_vfork=1')
    try:rpc('/bin/launchctl','bootstrap','system','/Library/RDXNU-P0/tty-console.plist')
    except Exception:
        restore_gate();raise
    log='';state=''
    prompt='[root@' if args.systemd else 'rdxnu-arch# '
    for attempt in range(20 if args.systemd else 8):
        log=rpc('/bin/cat','/var/tmp/rdxnu-tty-console.log').decode(errors='replace');state=status()
        if 'TTY_CONSOLE_DISPLAY_READY' in log and prompt in log:break
        if 'state = running' not in state:break
        time.sleep(1)
    ready='TTY_CONSOLE_DISPLAY_READY' in log and prompt in log and 'state = running' in state
    (OUT/'vm-console.log').write_text(log)
    role='trial' if use_trial else 'installed' if args.installed else 'installer'
    report=dict(kernel_uuid=uuid,volume_uuid=volume['volume_uuid'],root_role=role,fixture_sha256=hashes,console_started=ready,session_mode='systemd' if args.systemd else 'shell',experimental_spawn_enabled=args.systemd,amfi_development_policy=True,standalone_hid_service=True,typed_keyboard_input_pass=False,full_job_control_pass=False,full_init_boot_pass=False)
    (OUT/'vm-console-start.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(log)
    if not ready:
        if status():rpc('/bin/launchctl','bootout','system/'+LABEL)
        restore_gate();raise SystemExit(1)
if __name__=='__main__':
    with volume_lock():main()
