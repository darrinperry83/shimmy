#!/usr/bin/env python3
"""Build one raw ELF and compare boot/random proc UUID behavior on real Linux."""
import hashlib,json,subprocess
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
OUT=ABI/'out/procidentity'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def run(argv):
 r=subprocess.run(list(map(str,argv)),capture_output=True,text=True,timeout=60)
 if r.returncode:raise RuntimeError(r.stdout+r.stderr)
 return r.stdout+r.stderr
def main():
 OUT.mkdir(exist_ok=True)
 run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-c',ABI/'procidentity/probe.c','-o',OUT/'probe.o'])
 run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'probe.o','-o',OUT/'probe'])
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',ABI/'cgroup/run.c','-o',OUT/'run'])
 log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work:ro',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/cgroup/run.c -o /tmp/proc-run && unshare --uts /tmp/proc-run /work/out/procidentity/probe'])
 if any(log.count(marker+'\n')!=1 for marker in ('LINUX_PROC_BOOT_RANDOM_IDENTITY_PASS','LINUX_PROC_HOSTNAME_PASS','LINUX_PROC_CAPABILITY_STATUS_PASS','LINUX_UTS_NAMESPACE_PASS')):raise ValueError(log)
 (OUT/'linux-reference.log').write_text(log)
 report=dict(linux_reference_pass=True,linux_image=IMAGE,linux_reference_kernel=run(['docker','run','--rm','--network','none',IMAGE,'uname','-r']).strip(),linux_elf_sha256=digest(OUT/'probe'),native_supervisor_sha256=digest(OUT/'run'),probe_source_sha256=digest(ABI/'procidentity/probe.c'),supervisor_source_sha256=digest(ABI/'cgroup/run.c'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_runtime_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(log)
if __name__=='__main__':main()
