#!/usr/bin/env python3
"""Build the diagnostic against pinned glibc; no native success claim."""
import hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
OUT=HERE.parent/'out/entry'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def main():
 OUT.mkdir(exist_ok=True)
 command=['docker','run','--rm','--network','none','-v',str(HERE.parent)+':/work',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/entry/probe.c -o /work/out/entry/dynamic && /work/out/entry/dynamic']
 result=subprocess.run(command,capture_output=True,text=True,timeout=40)
 if result.returncode or 'LINUX_ENTRY_SCRATCH_REGISTER_PASS\n' not in result.stdout:raise RuntimeError(result.stdout+result.stderr)
 (OUT/'linux-reference.log').write_text(result.stdout+result.stderr)
 subprocess.run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',str(HERE/'run.c'),'-o',str(OUT/'run')],check=True)
 report=dict(linux_reference_pass=True,linux_image=IMAGE,linux_elf_sha256=hashlib.sha256((OUT/'dynamic').read_bytes()).hexdigest(),native_supervisor_sha256=hashlib.sha256((OUT/'run').read_bytes()).hexdigest(),native_runtime_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
 print(json.dumps(report,indent=2))
if __name__=='__main__':main()
