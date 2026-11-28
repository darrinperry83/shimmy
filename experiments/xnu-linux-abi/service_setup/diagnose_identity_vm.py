#!/usr/bin/env python3
"""Saved-ID, supplementary authorization and spawn independence on real XNU."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,verify,container,MANIFEST,TARGET
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/service_setup/identity'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live UUID must match exactly one current build')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference missing')
 for path,key in [(ABI/'service_setup/identity_probe.c','probe_source_sha256'),(ABI/'service_setup/identity_run.c','supervisor_source_sha256'),(OUT/'dynamic','linux_elf_sha256'),(OUT/'run','native_supervisor_sha256')]:
  if digest(path)!=fixture[key]:raise ValueError('fixture changed: '+str(path))
 with volume_lock():
  ensure_root_idle();verify(json.loads(MANIFEST.read_text()),container())
  enabled=bool(int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork')))
  deploy(OUT/'dynamic',TARGET+'/usr/bin/identity-probe');deploy(OUT/'run','/Library/RDXNU-P0/identity-run')
  rpc('/bin/chmod','755',TARGET+'/usr/bin/identity-probe','/Library/RDXNU-P0/identity-run')
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
  command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/identity-run',TARGET]
  r=subprocess.run(command,env=env,capture_output=True,timeout=45)
  stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(r.stdout);stderr.write_bytes(r.stderr)
  resources={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in ('rdxnu_linux_domains_live','rdxnu_linux_mm_live','rdxnu_pidfd_live')}
 bounding_pass=r.stdout.count(b'IDENTITY_EMPTY_BOUND_EXEC_PASS\n')==1
 setpcap_pass=r.stdout.count(b'IDENTITY_NO_SETPCAP_EXEC_PASS\n')==1
 chown_pass=r.stdout.count(b'IDENTITY_CHOWN_ONLY_EXEC_PASS\n')==1
 passed=r.returncode==0 and bounding_pass and setpcap_pass and chown_pass and r.stdout.count(b'LINUX_IDENTITY_TRANSITIONS_PASS\n')==1 and r.stdout.count(b'LINUX_IDENTITY_VFORK_INDEPENDENCE_PASS\n')==int(enabled) and not any(resources.values())
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,status=r.returncode,native_identity_transitions_pass=passed,native_empty_bounding_set_exec_pass=bounding_pass,native_dropped_setpcap_exec_pass=setpcap_pass,native_chown_only_exec_pass=chown_pass,experimental_vfork_enabled=enabled,resources_after_cleanup=resources,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_init_boot_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
