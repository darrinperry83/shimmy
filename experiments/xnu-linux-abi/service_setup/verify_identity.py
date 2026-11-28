#!/usr/bin/env python3
"""Reference saved IDs, atomic refusals, group authorization and exec fixups."""
import hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/service_setup/identity'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(args):
 r=subprocess.run(args,capture_output=True,text=True,timeout=45)
 if r.returncode:raise RuntimeError(r.stdout+r.stderr)
 return r.stdout
def main():
 OUT.mkdir(parents=True,exist_ok=True)
 base=['docker','run','--rm','--network','none','-v',str(ABI)+':/work',IMAGE]
 root=run(base+['sh','-c','cc -O2 -Wall -Wextra -Werror /work/service_setup/identity_probe.c /work/vfork/clone.S -o /work/out/service_setup/identity/dynamic && /work/out/service_setup/identity/dynamic --vfork'])
 if root.count('LINUX_IDENTITY_TRANSITIONS_PASS')!=1:raise ValueError('missing reference markers')
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',str(HERE/'identity_run.c'),'-o',str(OUT/'run')])
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror','-DRD_EXERCISE_LOGIN',str(ABI/'pid/manager.c'),'-o',str(OUT/'login-run')])
 (OUT/'linux-reference.log').write_text(root)
 report=dict(linux_reference_pass=True,linux_reference_kernel=run(base+['uname','-r']).strip(),linux_image=IMAGE,linux_elf_sha256=digest(OUT/'dynamic'),native_supervisor_sha256=digest(OUT/'run'),probe_source_sha256=digest(HERE/'identity_probe.c'),supervisor_source_sha256=digest(HERE/'identity_run.c'),native_login_supervisor_sha256=digest(OUT/'login-run'),login_supervisor_source_sha256=digest(ABI/'pid/manager.c'),login_exercise_source_sha256=digest(HERE/'login_exercise.h'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_runtime_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
