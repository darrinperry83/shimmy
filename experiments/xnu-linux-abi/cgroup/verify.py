#!/usr/bin/env python3
"""Build the same cgroup hierarchy ABI fixture for Linux reference and native XNU execution."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/cgroup'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def run(command):
    result=subprocess.run(list(map(str,command)),stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=45)
    if result.returncode:raise RuntimeError(result.stdout)
    return result.stdout
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    global OUT
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--linux-reference',action='store_true');parser.add_argument('--notifications',action='store_true');parser.add_argument('--mount-topology',action='store_true');args=parser.parse_args()
    if args.notifications:OUT=ABI/'out/cgroup-notify'
    if args.mount_topology:OUT=ABI/'out/cgroup-topology'
    OUT.mkdir(exist_ok=True)
    run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-c',HERE/'probe.c','-o',OUT/'probe.o']+(['-DRD_CGROUP_NOTIFY=1'] if args.notifications else [])+(['-DRD_CGROUP_TOPOLOGY=1'] if args.mount_topology else []))
    run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'probe.o','-o',OUT/'cgroup-probe'])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'run.c','-o',OUT/'cgroup-run'])
    report=dict(mount_topology_fixture=args.mount_topology,notification_fixture=args.notifications,linux_elf_sha256=digest(OUT/'cgroup-probe'),native_supervisor_sha256=digest(OUT/'cgroup-run'),linux_reference_pass=False,xnu_runtime_pass=False)
    if args.linux_reference:
        log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work:ro',IMAGE,'sh','-c',f'cc -O2 -Wall -Wextra -Werror /work/cgroup/run.c -o /tmp/cgroup-run && /tmp/cgroup-run /work/out/{OUT.name}/cgroup-probe'])
        if log.count('LINUX_CGROUP_HIERARCHY_PASS\n')!=1:raise ValueError('missing signal reference gate')
        if log.count('LINUX_CGROUP_PIDS_PASS\n')!=1:raise ValueError('missing PID controller reference gate')
        if args.notifications and log.count('LINUX_CGROUP_INOTIFY_PASS\n')!=1:raise ValueError('missing inotify reference gate')
        if args.mount_topology and log.count('LINUX_SYSFS_CGROUP_MOUNT_PASS\n')!=1:raise ValueError('missing mount topology reference gate')
        (OUT/'linux-reference.log').write_text(log)
        report.update(linux_reference_pass=True,linux_image=IMAGE,linux_reference_log_sha256=digest(OUT/'linux-reference.log'))
    (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
