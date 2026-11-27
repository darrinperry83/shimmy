#!/usr/bin/env python3
"""A bounded attempt, preserving the actual failure rather than claiming success."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,container,verify,MANIFEST
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/spawn'
def main():
 with volume_lock():
  verify(json.loads(MANIFEST.read_text()),container())
  ensure_root_idle()
  check=json.loads((OUT/'verification.json').read_text())
  if not check['linux_reference_pass']:raise ValueError('reference required')
  if hashlib.sha256((OUT/'dynamic').read_bytes()).hexdigest()!=check['linux_elf_sha256']:raise ValueError('fixture changed')
  uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
  candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
  if len(candidates)!=1:raise ValueError('unknown kernel')
  source=audit(candidates[0])
  deploy(OUT/'dynamic','/Library/RDXNU/arch-root/usr/bin/spawn-probe')
  deploy(OUT/'run','/Library/RDXNU-P0/spawn-run')
  rpc('/bin/chmod','755','/Library/RDXNU/arch-root/usr/bin/spawn-probe','/Library/RDXNU-P0/spawn-run')
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
  try:
   result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/spawn-run','/Library/RDXNU/arch-root'],env=env,capture_output=True,timeout=30)
  except subprocess.TimeoutExpired as error:
   (OUT/'stdout.log').write_bytes(error.stdout or b'')
   (OUT/'stderr.log').write_bytes(error.stderr or b'')
   (OUT/'runtime.json').write_text(json.dumps(dict(kernel_uuid=uuid,source_audit=source,status=124,posix_spawn_pass=False,full_init_boot_pass=False),indent=2)+'\n')
   raise
  (OUT/'stdout.log').write_bytes(result.stdout);(OUT/'stderr.log').write_bytes(result.stderr)
  trace=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_mount_errors');(OUT/'trace.log').write_bytes(trace)
  passed=result.returncode==0 and b'LINUX_POSIX_SPAWN_PASS' in result.stdout
  report=dict(kernel_uuid=uuid,source_audit=source,status=result.returncode,posix_spawn_pass=passed,full_init_boot_pass=False)
  (OUT/'runtime.json').write_text(json.dumps(report,indent=2)+'\n')
  print(json.dumps(report,indent=2));print(result.stdout.decode());print(result.stderr.decode())
  if not passed:raise SystemExit(1)
if __name__=='__main__':main()
