#!/usr/bin/env python3
"""Prepare/verify the selected APFS root inside the disposable Tart fixture only.

Default is a read-only plan. --create adds one case-sensitive volume to the
existing VM container; it never formats an existing volume or changes partitions.
All diskutil invocations run through Tart RPC, never on the development Mac.
"""
import argparse,json,os,plistlib,re,subprocess,uuid,fcntl
from contextlib import contextmanager
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
DATA_UUID='B03F48F5-E227-43CA-A969-37D1A0D7822E'
CONTAINER_UUID='25CC0491-F8C9-4ADF-A689-B3A54F02B5BC'
NAME='RDXNUArch'
TARGET='/Library/RDXNU/arch-root'
MANIFEST=ABI/'out/installer/vm-volume.json'
SYSTEM_NAME='RDXNUArchSystem'
SYSTEM_TARGET='/Library/RDXNU/arch-system'
SYSTEM_MANIFEST=ABI/'out/installer/vm-system-volume.json'
TRIAL_NAME='RDXNUArchTrial'
TRIAL_MANIFEST=ABI/'out/installer/vm-trial-volume.json'

def trial_slot(value):
    if not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,15}',value):
        raise argparse.ArgumentTypeError('use 1–16 lowercase letters, digits or hyphens')
    return value

def trial_volume(slot):
    if slot is None:return TRIAL_MANIFEST,TRIAL_NAME
    return TRIAL_MANIFEST.with_name(f'vm-trial-volume-{slot}.json'),f'{TRIAL_NAME}-{slot}'

def recorded_systems():
    yield SYSTEM_MANIFEST,SYSTEM_NAME
    yield trial_volume(None)
    for path in TRIAL_MANIFEST.parent.glob('vm-trial-volume-*.json'):
        suffix=path.stem.removeprefix('vm-trial-volume-')
        yield trial_volume(trial_slot(suffix))

@contextmanager
def volume_lock():
    MANIFEST.parent.mkdir(parents=True,exist_ok=True)
    with (MANIFEST.parent/'vm-volume.lock').open('a') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        yield

def rpc(*args, timeout=45):
    env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
    result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80',*args],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=timeout)
    if result.returncode:raise RuntimeError(f'VM command failed: {args!r}: {result.stderr.decode(errors="replace")}')
    return result.stdout

def ensure_root_idle():
    # volume_lock serializes host operations; a live display session continues
    # after its starter exits, and owns mounts in this root until it stops.
    for line in rpc('/bin/launchctl','list').decode().splitlines():
        fields=line.split()
        if len(fields)==3 and fields[2]=='org.rdxnu.tty-console' and fields[0].isdigit():
            raise ValueError('live console owns the root; stop it with start_vm_tty.py --stop before a root diagnostic')

def info(value):return plistlib.loads(rpc('/usr/sbin/diskutil','info','-plist',value))
def container():
    if rpc('/usr/sbin/sysctl','-n','kern.hv_vmm_present').strip()!=b'1':raise ValueError('not a VM')
    if b'ARM64_VMAPPLE' not in rpc('/usr/bin/uname','-v'):raise ValueError('not the custom VMAPPLE fixture')
    data=info('/System/Volumes/Data')
    if data.get('VolumeUUID')!=DATA_UUID or 'AppleVirtIOStorageDevice' not in data.get('DeviceTreePath',''):raise ValueError('unexpected VM Data volume')
    containers=plistlib.loads(rpc('/usr/sbin/diskutil','apfs','list','-plist'))['Containers']
    matches=[c for c in containers if c['APFSContainerUUID']==CONTAINER_UUID and any(v['APFSVolumeUUID']==DATA_UUID for v in c['Volumes'])]
    if len(matches)!=1:raise ValueError('expected Data/container UUID pair is absent')
    c=matches[0]
    if c['ContainerReference']!=data['APFSContainerReference']:raise ValueError('container reference changed during query')
    return c

def check_record(record,c,name,target):
    if record.get('container_uuid')!=CONTAINER_UUID or record.get('data_uuid')!=DATA_UUID or record.get('mountpoint')!=target:raise ValueError('unexpected root record')
    matches=[v for v in c['Volumes'] if v['APFSVolumeUUID']==record['volume_uuid']]
    if len(matches)!=1 or matches[0]['Name']!=name:raise ValueError('recorded root volume is absent or renamed')

def verify(record,c,*,name=NAME,target=TARGET):
    check_record(record,c,name,target)
    try:fs=info(target)
    except RuntimeError as error:raise ValueError('root target is not mounted; refusing Data fallback') from error
    if fs.get('VolumeUUID')!=record['volume_uuid'] or fs.get('APFSContainerReference')!=c['ContainerReference']:raise ValueError('target directory is not the recorded APFS volume; refusing Data fallback')
    if fs.get('MountPoint') not in (target,'/System/Volumes/Data'+target):raise ValueError('unexpected mountpoint')
    if fs.get('FilesystemType')!='apfs' or 'case-sensitive' not in fs.get('FilesystemUserVisibleName','').lower():raise ValueError('root is not case-sensitive APFS')
    if not fs.get('GlobalPermissionsEnabled') or not fs.get('WritableVolume'):raise ValueError('root must enforce ownership and be writable')
    return fs

def mount_recorded(record,c,*,name=NAME,target=TARGET):
    check_record(record,c,name,target)
    mounted=info(record['volume_uuid']).get('MountPoint')
    if mounted not in (target,'/System/Volumes/Data'+target):
        rpc('/bin/mkdir','-p',target)
        rpc('/bin/test','!','-L',target)
        try:destination=info(target)
        except RuntimeError:destination={}
        if destination.get('MountPoint') in (target,'/System/Volumes/Data'+target):
            raise ValueError('a different volume occupies the requested mountpoint')
        if rpc('/bin/ls','-A',target).strip():raise ValueError('unmounted target directory is not empty')
        if mounted:rpc('/usr/sbin/diskutil','unmount',record['volume_uuid'])
        rpc('/usr/sbin/diskutil','mount','-mountPoint',target,record['volume_uuid'])

def select_system(record,c,name):
    check_record(record,c,name,SYSTEM_TARGET)
    previous=None
    try:mounted=info(SYSTEM_TARGET)
    except RuntimeError:mounted={}
    for other_manifest,other_name in recorded_systems():
        if other_name==name or not other_manifest.exists():continue
        other=json.loads(other_manifest.read_text())
        if mounted.get('VolumeUUID')==other['volume_uuid']:
            verify(other,c,name=other_name,target=SYSTEM_TARGET)
            ensure_root_idle()
            rpc('/usr/sbin/diskutil','unmount',other['volume_uuid'])
            previous=(other,other_name)
            break
    try:
        mount_recorded(record,c,name=name,target=SYSTEM_TARGET)
        return verify(record,c,name=name,target=SYSTEM_TARGET)
    except (RuntimeError, ValueError):
        if previous is not None:
            other,other_name=previous
            if info(record['volume_uuid']).get('MountPoint') in (
                    SYSTEM_TARGET,'/System/Volumes/Data'+SYSTEM_TARGET):
                rpc('/usr/sbin/diskutil','unmount',record['volume_uuid'])
            mount_recorded(other,c,name=other_name,target=SYSTEM_TARGET)
            verify(other,c,name=other_name,target=SYSTEM_TARGET)
        raise

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--create',action='store_true');parser.add_argument('--mount',action='store_true')
    parser.add_argument('--system',action='store_true',help='verify or mount the separately recorded installed system volume')
    trials=parser.add_mutually_exclusive_group()
    trials.add_argument('--trial',action='store_true',help='select the system installed during a recovery trial')
    trials.add_argument('--trial-slot',type=trial_slot,help='select a named recovery trial')
    args=parser.parse_args()
    if (args.trial or args.trial_slot) and not args.system:parser.error('trial selection requires --system')
    if args.system and args.create:parser.error('--system requires an existing installed volume record')
    c=container()
    if args.system:
        manifest,name=trial_volume(args.trial_slot) if args.trial or args.trial_slot else (SYSTEM_MANIFEST,SYSTEM_NAME)
        record=json.loads(manifest.read_text())
        if record.get('install_state')!='configured':raise ValueError('installed system is not configured')
        if args.mount:
            fs=select_system(record,c,name)
        else:
            fs=verify(record,c,name=name,target=SYSTEM_TARGET)
        print(json.dumps(dict(record,verified=True,device=fs['DeviceIdentifier']),indent=2));return
    if MANIFEST.exists():
        record=json.loads(MANIFEST.read_text())
        if args.mount:mount_recorded(record,c)
        fs=verify(record,c)
        if not record.get('case_probe_pass'):raise ValueError('native case-sensitivity probe has not passed')
        print(json.dumps(dict(record,verified=True,device=fs['DeviceIdentifier']),indent=2));return
    if any(v['Name']==NAME for v in c['Volumes']):raise ValueError('unrecorded volume with reserved name; inspect before adopting')
    plan=dict(vm='rdxnu-25f80',data_uuid=DATA_UUID,container_uuid=CONTAINER_UUID,container_reference=c['ContainerReference'],name=NAME,format='APFSX',mountpoint=TARGET,container_free=c['CapacityFree'])
    if not args.create:print(json.dumps(dict(plan,action='plan only'),indent=2));return
    if c['CapacityFree']<4*1024**3:raise ValueError('insufficient VM container free space')
    # mkdir without -p for the mountpoint refuses an existing directory. Its
    # parent is dedicated bootstrap storage on the disposable guest Data volume.
    rpc('/bin/mkdir','-p','/Library/RDXNU');rpc('/bin/mkdir',TARGET)
    before={v['APFSVolumeUUID'] for v in c['Volumes']}
    rpc('/usr/sbin/diskutil','apfs','addVolume',c['ContainerReference'],'APFSX',NAME,'-mountpoint',TARGET)
    after=container();created=[v for v in after['Volumes'] if v['APFSVolumeUUID'] not in before]
    if len(created)!=1 or created[0]['Name']!=NAME:raise ValueError('unexpected volume creation result')
    record=dict(plan,volume_uuid=created[0]['APFSVolumeUUID'],case_probe_pass=False,installer_boot_pass=False)
    MANIFEST.parent.mkdir(parents=True,exist_ok=True);MANIFEST.write_text(json.dumps(record,indent=2)+'\n')
    rpc('/usr/sbin/diskutil','enableOwnership',record['volume_uuid']);fs=verify(record,after)
    probe=TARGET+'/.rdxnu-case-'+uuid.uuid4().hex;rpc('/bin/mkdir',probe)
    try:
        rpc('/usr/bin/touch',probe+'/Case',probe+'/case')
        upper=rpc('/usr/bin/stat','-f','%i',probe+'/Case').strip();lower=rpc('/usr/bin/stat','-f','%i',probe+'/case').strip()
        if upper==lower:raise ValueError('native case probe aliases two distinct names')
    finally:
        rpc('/bin/rm','-f',probe+'/Case',probe+'/case');rpc('/bin/rmdir',probe)
    record['case_probe_pass']=True;MANIFEST.write_text(json.dumps(record,indent=2)+'\n')
    print(json.dumps(dict(record,verified=True,device=fs['DeviceIdentifier']),indent=2))

def prepare_resolver_loopback():
    """Provision the DNS stub addresses on the verified VM's native loopback."""
    container()
    interface = '/sbin/ifconfig'
    existing = rpc(interface, 'lo0').decode().splitlines()
    if not existing or 'LOOPBACK' not in existing[0]:
        raise ValueError('VM lo0 is not a loopback interface')
    addresses = {fields[1] for line in existing
                 if len(fields := line.split()) >= 2 and fields[0] == 'inet'}
    added = []
    try:
        for address in ('127.0.0.53', '127.0.0.54'):
            if address in addresses:
                continue
            rpc(interface, 'lo0', 'inet', address, 'netmask', '255.255.255.255', 'alias')
            added.append(address)
    except RuntimeError:
        for address in reversed(added):
            rpc(interface, 'lo0', 'inet', address, '-alias')
        raise

if __name__=='__main__':
    with volume_lock():main()
