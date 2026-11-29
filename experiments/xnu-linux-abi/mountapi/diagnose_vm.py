#!/usr/bin/env python3
"""Qualify native detached mounts, read-only credentials and descriptor lifetime."""
import hashlib,json,os,subprocess,sys,time
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,verify,container,MANIFEST,TARGET
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/mountapi'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 suffix=''
 markers=(b'LINUX_MOUNTAPI_PASS\n',b'LINUX_ROOT_DEVICE_IDENTITY_PASS\n',b'LINUX_BIND_SUBTREE_PASS\n',b'LINUX_PRIVATE_MOUNT_VIEW_PASS\n',b'LINUX_MOUNT_MOVE_ROOT_PASS\n',b'LINUX_BIND_FILE_MMAP_PASS\n',b'LINUX_MOUNT_SHARED_PEERS_PASS\n',b'NATIVE_PRIVATE_MOUNT_HIDDEN_PASS\n')
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 vm_out=ABI/'out/vmapple'
 candidate=vm_out/'staged'/uuid.lower()
 if not candidate.exists():
  candidates=[p.parent for p in vm_out.glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
  if len(candidates)!=1:raise ValueError('live UUID must match a staged or current build')
  candidate=candidates[0]
 source=audit(candidate)
 if source['kernel_uuid']!=uuid:raise ValueError('source audit UUID does not match live kernel')
 fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference missing')
 for name,key in [('probe.c','probe_source_sha256'),('run.c','supervisor_source_sha256')]:
  if digest(ABI/'mountapi'/name)!=fixture.get(key):raise ValueError('fixture source changed: '+name)
 for name,key in [('dynamic','linux_elf_sha256'),('run','native_supervisor_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('fixture changed: '+name)
 with volume_lock():
  ensure_root_idle();verify(json.loads(MANIFEST.read_text()),container())
  deploy(OUT/'dynamic',TARGET+'/usr/bin/mountapi-probe');deploy(OUT/'run','/Library/RDXNU-P0/mountapi-run')
  rpc('/bin/chmod','755',TARGET+'/usr/bin/mountapi-probe','/Library/RDXNU-P0/mountapi-run')
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm');cases=[]
  knob='kern.rdxnu_linux_mount_namespaces'
  previous=int(rpc('/usr/sbin/sysctl','-n',knob))
  try:
   rpc('/usr/sbin/sysctl',knob+'=1')
   command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/mountapi-run',TARGET]
   r=subprocess.run(command,env=env,capture_output=True,timeout=45);cases.append(r)
   (OUT/('vm'+suffix+'-case-1.log')).write_bytes(r.stdout+r.stderr)
  finally:
   rpc('/usr/sbin/sysctl',f'{knob}={previous}')
  stdout=OUT/('vm'+suffix+'-stdout.log');stderr=OUT/('vm'+suffix+'-stderr.log')
  stdout.write_bytes(b''.join(r.stdout for r in cases));stderr.write_bytes(b''.join(r.stderr for r in cases))
  samples=[];started=time.monotonic()
  while True:
   resources={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in ('rdxnu_fscontexts_live','rdxnu_detached_mounts','rdxnu_mount_cleanup_pending','rdxnu_mount_namespaces_live')}
   samples.append(dict(elapsed_seconds=time.monotonic()-started,**resources))
   if not any(resources.values()) or time.monotonic()-started>6:break
   time.sleep(.1)
  live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_domains_live'))
  mm_live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_mm_live'))
  pidfd_live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_pidfd_live'))
 passed=len(cases)==1 and all(r.returncode==0 and all(r.stdout.count(marker)==1 for marker in markers) for r in cases) and live==0 and mm_live==0 and pidfd_live==0 and not any(resources.values())
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,cleanup_samples=samples,statuses=[r.returncode for r in cases],linux_mountapi_pass=passed,native_domains_after_cleanup=live,native_mm_objects_after_cleanup=mm_live,native_pidfd_objects_after_cleanup=pidfd_live,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_init_boot_pass=False)
 (OUT/('runtime'+suffix+'-verification.json')).write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
