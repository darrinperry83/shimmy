#!/usr/bin/env python3
"""Compare atomic ppoll masks, interrupted frames, timeout and error restoration."""
import hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/events/ppoll-mask'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(args):
 r=subprocess.run(args,capture_output=True,text=True,timeout=45)
 if r.returncode:raise RuntimeError(r.stdout+r.stderr)
 return r.stdout
def main():
 OUT.mkdir(parents=True,exist_ok=True)
 base=['docker','run','--rm','--network','none','-v',str(ABI)+':/work',IMAGE]
 root=run(base+['sh','-c','cc -O2 -Wall -Wextra -Werror /work/events/ppoll_mask_probe.c -o /work/out/events/ppoll-mask/dynamic && /work/out/events/ppoll-mask/dynamic'])
 nonroot=run(base[:-1]+['--user','65534:65534',IMAGE,'/work/out/events/ppoll-mask/dynamic'])
 if root.count('LINUX_PPOLL_MASK_PASS')!=1 or nonroot.count('LINUX_PPOLL_MASK_PASS')!=1:raise ValueError('missing reference markers')
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',str(HERE/'ppoll_mask_run.c'),'-o',str(OUT/'run')])
 (OUT/'linux-reference.log').write_text(root+nonroot)
 report=dict(linux_reference_pass=True,linux_reference_kernel=run(base+['uname','-r']).strip(),linux_image=IMAGE,linux_elf_sha256=digest(OUT/'dynamic'),native_supervisor_sha256=digest(OUT/'run'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_runtime_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
