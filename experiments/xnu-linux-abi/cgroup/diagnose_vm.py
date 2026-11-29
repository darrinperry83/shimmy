#!/usr/bin/env python3
"""Run the hash-verified Linux cgroup fixture on the current audited VM kernel."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'installer'))
from vm_volume import ABI,rpc
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit

OUT=ABI/'out/cgroup'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    global OUT
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--notifications',action='store_true');parser.add_argument('--mount-topology',action='store_true');args=parser.parse_args()
    if args.notifications:OUT=ABI/'out/cgroup-notify'
    if args.mount_topology:OUT=ABI/'out/cgroup-topology'
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json')
                if json.loads(p.read_text())['kernel_uuid']==uuid]
    if len(candidates)!=1:raise ValueError('live VM must match one current candidate')
    source=audit(candidates[0])
    fixture=json.loads((OUT/'verification.json').read_text())
    if not fixture['linux_reference_pass']:raise ValueError('Linux cgroup reference required')
    for name,key in [('cgroup-probe','linux_elf_sha256'),('cgroup-run','native_supervisor_sha256')]:
        if digest(OUT/name)!=fixture[key]:raise ValueError('cgroup fixture changed')
        deploy(OUT/name,'/Library/RDXNU-P0/'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/'+name)
    env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
    result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80',
        '/Library/RDXNU-P0/cgroup-run','/Library/RDXNU-P0/cgroup-probe'],env=env,
        stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30)
    stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(result.stdout);stderr.write_bytes(result.stderr)
    pids_pass=result.stdout.count(b'LINUX_CGROUP_PIDS_PASS\n')==1
    passed=result.returncode==0 and pids_pass and result.stdout.count(b'LINUX_CGROUP_HIERARCHY_PASS\n')==1 and result.stdout.count(b'NATIVE_CGROUP_CONTROL_PASS\n')==1
    if args.notifications:passed=passed and result.stdout.count(b'LINUX_CGROUP_INOTIFY_PASS\n')==1
    if args.mount_topology:passed=passed and result.stdout.count(b'LINUX_SYSFS_CGROUP_MOUNT_PASS\n')==1
    report=dict(mount_topology_fixture=args.mount_topology,xnu_sysfs_cgroup_mount_pass=passed if args.mount_topology else False,notification_fixture=args.notifications,xnu_cgroup_inotify_core_pass=passed if args.notifications else False,kernel_uuid=uuid,fixture=fixture,source_audit=source,supervisor_status=result.returncode,
        xnu_cgroup_hierarchy_core_pass=passed,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),
        pids_controller_pass=passed and pids_pass,resource_controllers_pass=False,full_cgroup_abi_pass=False,full_init_boot_pass=False)
    (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2));print(result.stdout.decode(errors='replace'));print(result.stderr.decode(errors='replace'))
    if not passed:raise SystemExit(1)
if __name__=='__main__':main()
