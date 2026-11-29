#!/usr/bin/env python3
"""Check shared proc identities against the actual native XNU boot session."""
import hashlib,json,os,re,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/procidentity'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live UUID must match one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not source['all_compiled_overlays_match'] or not source['source_restored'] or not fixture['linux_reference_pass']:raise ValueError('source audit and Linux reference required')
 for path,key in [(OUT/'probe','linux_elf_sha256'),(OUT/'run','native_supervisor_sha256'),(ABI/'procidentity/probe.c','probe_source_sha256'),(ABI/'cgroup/run.c','supervisor_source_sha256')]:
  if digest(path)!=fixture[key]:raise ValueError('fixture changed: '+str(path))
 with volume_lock():
  ensure_root_idle();native_boot=rpc('/usr/sbin/sysctl','-n','kern.bootsessionuuid').decode().strip().lower()
  native_hostname=rpc('/bin/hostname')
  for name in ['probe','run']:
   deploy(OUT/name,'/Library/RDXNU-P0/procidentity-'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/procidentity-'+name)
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm');results=[]
  for index in range(2):
   with (OUT/f'vm-{index}-stdout.log').open('wb') as out,(OUT/f'vm-{index}-stderr.log').open('wb') as err:
    result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/procidentity-run','/Library/RDXNU-P0/procidentity-probe'],env=env,stdout=out,stderr=err,timeout=30)
   results.append(result.returncode)
   if result.returncode:break
  hostname_unchanged=rpc('/bin/hostname')==native_hostname
  keys=['rdxnu_linux_domains_live','rdxnu_memfd_live','rdxnu_socket_live','rdxnu_abstract_live','rdxnu_linux_mm_live','rdxnu_linux_vfork_live','rdxnu_pidfd_live','rdxnu_fscontexts_live','rdxnu_detached_mounts','rdxnu_mount_cleanup_pending','rdxnu_mountinfo_live','rdxnu_uts_namespaces_live']
  counts={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in keys}
 logs=[(OUT/f'vm-{i}-stdout.log').read_text() for i in range(len(results))]
 ids=[re.findall(r'^PROC_BOOT_ID=([0-9a-f-]{36})$',log,re.M) for log in logs]
 passed=results==[0,0] and ids==[[native_boot],[native_boot]] and hostname_unchanged and all(
  all(log.count(marker+'\n')==1 for marker in ('LINUX_PROC_BOOT_RANDOM_IDENTITY_PASS','LINUX_PROC_HOSTNAME_PASS','LINUX_PROC_CAPABILITY_STATUS_PASS','LINUX_UTS_NAMESPACE_PASS','NATIVE_CGROUP_CONTROL_PASS'))
  for log in logs) and not any(counts.values())
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,statuses=results,native_boot_session_uuid=native_boot,linux_domain_boot_ids=ids,native_proc_boot_random_identity_pass=passed,native_proc_hostname_pass=passed,native_uts_namespace_pass=passed,darwin_hostname_unchanged=hostname_unchanged,cleanup_counts=counts,logs_sha256={p.name:digest(p) for p in OUT.glob('vm-*-*.log')},full_init_boot_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
 for i,log in enumerate(logs):print(log);print((OUT/f'vm-{i}-stderr.log').read_text())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
