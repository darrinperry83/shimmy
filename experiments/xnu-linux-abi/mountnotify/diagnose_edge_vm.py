#!/usr/bin/env python3
"""Separate native child-mount lifetime from mountinfo notification behavior."""
import argparse,hashlib,json,os,subprocess,sys,time
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/mountnotify-edge'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 parser=argparse.ArgumentParser();parser.add_argument('--new-api',action='store_true');args=parser.parse_args();args.visibility_only=False;args.epoll=False
 global OUT
 if args.new_api:OUT=OUT.with_name(OUT.name+'-newapi')
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('matching current candidate required')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if digest(ABI/'mountnotify/probe.c')!=fixture['included_probe_source_sha256']:raise ValueError('included probe changed')
 if not source['all_compiled_overlays_match'] or not source['source_restored'] or not fixture['linux_reference_pass']:raise ValueError('source audit and Linux reference required')
 for path,key in [(OUT/'probe','linux_elf_sha256'),(OUT/'run','native_supervisor_sha256'),(ABI/'mountnotify/edge_probe.c','probe_source_sha256'),(ABI/'mountnotify/run.c','supervisor_source_sha256')]:
  if digest(path)!=fixture[key]:raise ValueError('fixture changed: '+str(path))
 for old in OUT.glob('vm-*-*.log'):old.unlink()
 runtime=OUT/'runtime-verification.json';runtime.write_text(json.dumps(dict(kernel_uuid=uuid,native_mount_edge_nested_pass=False,native_mount_edge_readiness_pass=False,status='running',full_init_boot_pass=False),indent=2)+'\n')
 with volume_lock():
  ensure_root_idle()
  for name in ['probe','run']:deploy(OUT/name,'/Library/RDXNU-P0/mountnotify-'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/mountnotify-'+name)
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm');results=[]
  for index in range(2):
   with (OUT/f'vm-{index}-stdout.log').open('wb') as out,(OUT/f'vm-{index}-stderr.log').open('wb') as err:
    try:r=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/mountnotify-run','/Library/RDXNU-P0/mountnotify-probe'],env=env,stdout=out,stderr=err,timeout=30).returncode
    except subprocess.TimeoutExpired:r=124
   results.append(r)
   if r:break
  keys=['rdxnu_linux_domains_live','rdxnu_memfd_live','rdxnu_socket_live','rdxnu_abstract_live','rdxnu_linux_mm_live','rdxnu_linux_vfork_live','rdxnu_pidfd_live','rdxnu_fscontexts_live','rdxnu_detached_mounts','rdxnu_mount_cleanup_pending','rdxnu_owned_mounts_live','rdxnu_mountinfo_live'];started=time.monotonic();samples=[]
  while True:
   counts={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in keys};samples.append(dict(elapsed_seconds=time.monotonic()-started,counts=counts))
   if not any(counts.values()) or time.monotonic()-started>6:break
   time.sleep(.1)
 logs=[(OUT/f'vm-{i}-stdout.log').read_text() for i in range(len(results))];marker='LINUX_MOUNT_EDGE_NESTED_PASS\n'
 passed=results==[0,0] and all(log.count(marker)==1 and log.count('NATIVE_MOUNT_NOTIFY_CONTROL_PASS\n')==1 for log in logs) and not any(counts.values())
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,visibility_only=args.visibility_only,new_mount_api=args.new_api,readiness_api='nested-epoll',statuses=results,native_mount_edge_nested_pass=passed,native_mount_edge_readiness_pass=passed and not args.visibility_only,cleanup_samples=samples,logs_sha256={p.name:digest(p) for p in OUT.glob('vm-*-*.log')},full_init_boot_pass=False)
 runtime.write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
 for i,log in enumerate(logs):print(log);print((OUT/f'vm-{i}-stderr.log').read_text())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
