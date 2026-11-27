#!/usr/bin/env python3
"""Compare raw memfd byte I/O and seals on Linux."""
import argparse,hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
OUT=HERE.parent/'out/memfd'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def run(argv):
 r=subprocess.run(list(map(str,argv)),stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=40)
 if r.returncode:raise RuntimeError(r.stdout)
 return r.stdout
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--linux-reference',action='store_true');args=parser.parse_args();OUT.mkdir(exist_ok=True)
 run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-c',HERE/'probe.c','-o',OUT/'probe.o'])
 run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'probe.o','-o',OUT/'memfd-probe'])
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'run.c','-o',OUT/'memfd-run'])
 run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-DRD_MEMFD_CONSTRAINTS=1','-c',HERE/'probe.c','-o',OUT/'constraints.o'])
 run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'constraints.o','-o',OUT/'memfd-constraints'])
 report=dict(linux_elf_sha256=digest(OUT/'memfd-probe'),constraints_elf_sha256=digest(OUT/'memfd-constraints'),native_supervisor_sha256=digest(OUT/'memfd-run'),linux_reference_pass=False,xnu_runtime_pass=False)
 if args.linux_reference:
  log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{HERE.parent}:/work:ro',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/memfd/run.c -o /tmp/memfd-run && /tmp/memfd-run /work/out/memfd/memfd-probe'])
  if log.count('LINUX_MEMFD_SERIALIZATION_PASS\n')!=1 or log.count('NATIVE_MEMFD_CONTROL_PASS\n')!=1:raise ValueError(log)
  nonroot=run(['docker','run','--rm','--privileged','--network','none','-v',f'{HERE.parent}:/work:ro',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/memfd/run.c -o /tmp/memfd-run && /tmp/memfd-run /work/out/memfd/memfd-probe nonroot'])
  if nonroot.count('LINUX_MEMFD_SERIALIZATION_PASS\n')!=1 or nonroot.count('NATIVE_MEMFD_CONTROL_PASS\n')!=1:raise ValueError(nonroot)
  log+=nonroot
  (OUT/'linux-reference.log').write_text(log);report.update(linux_reference_pass=True,linux_image=IMAGE,linux_reference_log_sha256=digest(OUT/'linux-reference.log'))
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
