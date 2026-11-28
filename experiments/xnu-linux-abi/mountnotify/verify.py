#!/usr/bin/env python3
"""Compare child mount lifetime and held mountinfo notifications on real Linux."""
import argparse,hashlib,json,subprocess
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
OUT=ABI/'out/mountnotify'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def run(argv):
 r=subprocess.run(list(map(str,argv)),capture_output=True,text=True,timeout=60)
 if r.returncode:raise RuntimeError(r.stdout+r.stderr)
 return r.stdout+r.stderr
def main():
 global OUT
 parser=argparse.ArgumentParser();group=parser.add_mutually_exclusive_group();group.add_argument('--visibility-only',action='store_true');group.add_argument('--epoll',action='store_true');parser.add_argument('--new-api',action='store_true');args=parser.parse_args()
 if args.visibility_only:OUT=ABI/'out/mountnotify-visibility'
 if args.epoll:OUT=ABI/'out/mountnotify-epoll'
 if args.new_api:OUT=OUT.with_name(OUT.name+'-newapi')
 OUT.mkdir(exist_ok=True)
 run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror',*(['-DRD_MOUNT_VISIBILITY_ONLY=1'] if args.visibility_only else ['-DRD_MOUNT_EPOLL=1'] if args.epoll else []),*(['-DRD_MOUNT_NEWAPI=1'] if args.new_api else []),'-c',ABI/'mountnotify/probe.c','-o',OUT/'probe.o'])
 run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'probe.o','-o',OUT/'probe'])
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',ABI/'mountnotify/run.c','-o',OUT/'run'])
 log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work:ro',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/mountnotify/run.c -o /tmp/proc-run && /tmp/proc-run /work/'+str((OUT/'probe').relative_to(ABI))])
 marker='LINUX_CHILD_MOUNT_VISIBILITY_PASS\n' if args.visibility_only else 'LINUX_CHILD_MOUNT_VISIBILITY_NOTIFY_PASS\n'
 if log.count(marker)!=1:raise ValueError(log)
 (OUT/'linux-reference.log').write_text(log)
 report=dict(new_mount_api=args.new_api,readiness_api='none' if args.visibility_only else 'epoll' if args.epoll else 'ppoll',linux_reference_pass=True,linux_image=IMAGE,linux_reference_kernel=run(['docker','run','--rm','--network','none',IMAGE,'uname','-r']).strip(),linux_elf_sha256=digest(OUT/'probe'),native_supervisor_sha256=digest(OUT/'run'),probe_source_sha256=digest(ABI/'mountnotify/probe.c'),supervisor_source_sha256=digest(ABI/'mountnotify/run.c'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_runtime_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(log)
if __name__=='__main__':main()
