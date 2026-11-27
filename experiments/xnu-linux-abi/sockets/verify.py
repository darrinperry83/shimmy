#!/usr/bin/env python3
"""Compare raw Unix datagram signal sockets on Linux."""
import argparse,hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
OUT=HERE.parent/'out/sockets'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def run(argv):
 r=subprocess.run(list(map(str,argv)),stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=40)
 if r.returncode:raise RuntimeError(r.stdout)
 return r.stdout
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--linux-reference',action='store_true');args=parser.parse_args();OUT.mkdir(exist_ok=True)
 run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-c',HERE/'probe.c','-o',OUT/'probe.o'])
 run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'probe.o','-o',OUT/'sockets-probe'])
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'run.c','-o',OUT/'sockets-run'])
 run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-DRD_SOCKET_CONSTRAINTS=1','-c',HERE/'probe.c','-o',OUT/'constraints.o'])
 run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'constraints.o','-o',OUT/'sockets-constraints'])
 report=dict(linux_elf_sha256=digest(OUT/'sockets-probe'),constraints_elf_sha256=digest(OUT/'sockets-constraints'),native_supervisor_sha256=digest(OUT/'sockets-run'),linux_reference_pass=False,xnu_runtime_pass=False)
 if args.linux_reference:
  log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{HERE.parent}:/work:ro',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/sockets/run.c -o /tmp/sockets-run && /tmp/sockets-run /work/out/sockets/sockets-probe && /tmp/sockets-run /work/out/sockets/sockets-probe nonroot'])
  if log.count('NATIVE_DATAGRAM_PEER_CLOSE_CONTROL_PASS\n')!=2 or log.count('LINUX_UNIX_DATAGRAM_PAIR_PASS\n')!=2 or log.count('LINUX_UNIX_DATAGRAM_CORE_PASS\n')!=2 or log.count('NATIVE_SOCKET_CONTROL_PASS\n')!=2:raise ValueError(log)
  (OUT/'linux-reference.log').write_text(log);report.update(linux_reference_pass=True,linux_image=IMAGE,linux_reference_log_sha256=digest(OUT/'linux-reference.log'))
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
