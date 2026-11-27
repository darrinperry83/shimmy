#!/usr/bin/env python3
"""Exercise parent_death on the audited disposable VMAPPLE kernel only."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/lifecycle'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live VM must match one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference required')
 for name,key in [('lifecycle-probe','linux_elf_sha256'),('lifecycle-run','native_supervisor_sha256'),('lifecycle-constraints','constraints_elf_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('lifecycle fixture changed')
  deploy(OUT/name,'/Library/RDXNU-P0/'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/'+name)
 env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
 result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/lifecycle-run','/Library/RDXNU-P0/lifecycle-probe'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30)
 limits=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/lifecycle-run','/Library/RDXNU-P0/lifecycle-constraints'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30) if result.returncode==0 else subprocess.CompletedProcess([],125,b'',b'LIFECYCLE_CONSTRAINTS_SKIPPED_AFTER_CORE_FAILURE\n')
 stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(result.stdout+limits.stdout);stderr.write_bytes(result.stderr+limits.stderr)
 passed=result.returncode==0 and result.stdout.count(b'LINUX_PARENT_DEATH_CORE_PASS\n')==1 and result.stdout.count(b'NATIVE_LIFECYCLE_CONTROL_PASS\n')==1
 boundary=limits.returncode==0 and limits.stdout.count(b'LINUX_PARENT_DEATH_CORE_PASS\n')==1 and limits.stdout.count(b'XNU_LIFECYCLE_BOUNDARIES_PASS\n')==1
 report=dict(kernel_uuid=uuid,fixture=fixture,source_audit=source,supervisor_status=result.returncode,constraints_status=limits.returncode,xnu_parent_death_core_pass=passed,xnu_lifecycle_constraints_pass=boundary,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_process_abi_pass=False,full_init_boot_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not (passed and boundary):raise SystemExit(1)
if __name__=='__main__':main()
