#!/usr/bin/env python3
"""Qualify resource limits and native supplementary credentials on the guarded VM root."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,verify,container,MANIFEST,TARGET
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/service_setup'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 suffix=''
 marker=b'LINUX_SERVICE_SETUP_PASS\n'
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 vfork_enabled=bool(int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork')))
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live UUID must match exactly one current build')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference missing')
 for name,key in [('dynamic','linux_elf_sha256'),('run','native_supervisor_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('fixture changed: '+name)
 with volume_lock():
  ensure_root_idle();verify(json.loads(MANIFEST.read_text()),container())
  deploy(OUT/'dynamic',TARGET+'/usr/bin/service-setup-probe');deploy(OUT/'run','/Library/RDXNU-P0/service-setup-run')
  rpc('/bin/chmod','755',TARGET+'/usr/bin/service-setup-probe','/Library/RDXNU-P0/service-setup-run')
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm');cases=[]
  for extra in ([],['nonroot']):
   command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/service-setup-run',TARGET,*extra]
   r=subprocess.run(command,env=env,capture_output=True,timeout=45);cases.append(r)
   (OUT/('vm'+suffix+'-case-'+str(len(cases))+'.log')).write_bytes(r.stdout+r.stderr)
   if r.returncode:break
  stdout=OUT/('vm'+suffix+'-stdout.log');stderr=OUT/('vm'+suffix+'-stderr.log')
  stdout.write_bytes(b''.join(r.stdout for r in cases));stderr.write_bytes(b''.join(r.stderr for r in cases))
  live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_domains_live'))
  mm_live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_mm_live'))
  pidfd_live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_pidfd_live'))
 passed=len(cases)==2 and all(r.returncode==0 and r.stdout.count(marker)==1 and r.stdout.count(b'NATIVE_SERVICE_GROUP_CREDENTIALS_PASS\n')==1 and r.stdout.count(b'LINUX_SERVICE_VFORK_LIMITS_PASS\n')==int(vfork_enabled) for r in cases) and live==0 and mm_live==0 and pidfd_live==0
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,statuses=[r.returncode for r in cases],linux_service_setup_pass=passed,experimental_vfork_enabled=vfork_enabled,native_domains_after_cleanup=live,native_mm_objects_after_cleanup=mm_live,native_pidfd_objects_after_cleanup=pidfd_live,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_init_boot_pass=False)
 (OUT/('runtime'+suffix+'-verification.json')).write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
