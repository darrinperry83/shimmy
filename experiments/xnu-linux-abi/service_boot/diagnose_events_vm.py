#!/usr/bin/env python3
"""Compare the prepared real-libsystemd peer-bus fixture on an audited XNU VM."""
import hashlib,json,os,subprocess,sys,tarfile,time
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/service-events'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live kernel must match one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass'] or not source['all_compiled_overlays_match'] or not source['source_restored']:raise ValueError('verified source and Linux reference required')
 if digest(ABI/'service_boot/bus_event_probe.c')!=fixture['bus_fixture']['source_sha256']:raise ValueError('bus source changed')
 if digest(ABI/'service_boot/bus_event_run.c')!=fixture['native_supervisor_source_sha256'] or digest(OUT/'bus-event-run')!=fixture['native_supervisor_sha256']:raise ValueError('native supervisor changed')
 for name,sha in fixture['files'].items():
  if digest(OUT/'rootfs'/name)!=sha:raise ValueError('fixture dependency changed: '+name)
 runtime=OUT/'runtime-verification.json';runtime.write_text(json.dumps(dict(kernel_uuid=uuid,native_bus_event_reply_pass=False,status='running',full_init_boot_pass=False),indent=2)+'\n')
 archive=OUT/'rootfs.tar'
 with tarfile.open(archive,'w') as tar:
  for path in sorted((OUT/'rootfs').iterdir()):tar.add(path,arcname=path.name)
 identity=hashlib.sha256(json.dumps(fixture['files'],sort_keys=True).encode()).hexdigest()[:16]
 target='/private/tmp/rdxnu-service-events-'+identity
 with volume_lock():
  ensure_root_idle();deploy(archive,'/Library/RDXNU-P0/service-events-root.tar');deploy(OUT/'bus-event-run','/Library/RDXNU-P0/bus-event-run');rpc('/bin/chmod','755','/Library/RDXNU-P0/bus-event-run');rpc('/bin/mkdir','-p',target);rpc('/usr/bin/tar','-xf','/Library/RDXNU-P0/service-events-root.tar','-C',target)
  for name,sha in fixture['files'].items():
   if rpc('/usr/bin/shasum','-a','256',target+'/'+name).decode().split()[0]!=sha:raise ValueError('VM dependency changed: '+name)
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm');stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log'
  with stdout.open('wb') as out,stderr.open('wb') as err:
   try:status=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/bus-event-run',target],env=env,stdout=out,stderr=err,timeout=30).returncode
   except subprocess.TimeoutExpired:status=124
  keys=['rdxnu_linux_domains_live','rdxnu_memfd_live','rdxnu_socket_live','rdxnu_abstract_live','rdxnu_linux_mm_live','rdxnu_linux_vfork_live','rdxnu_pidfd_live','rdxnu_fscontexts_live','rdxnu_detached_mounts','rdxnu_mount_cleanup_pending']
  started=time.monotonic();samples=[]
  while True:
   counts={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in keys};samples.append(dict(elapsed_seconds=time.monotonic()-started,counts=counts))
   if not any(counts.values()) or time.monotonic()-started>6:break
   time.sleep(.1)
 log=stdout.read_text();passed=status==0 and log.count('LINUX_ORIGINAL_LIBSYSTEMD_PEER_BUS_EVENT_REPLY_PASS\n')==1 and log.count('ARCH_BUS_EVENT_NATIVE_PARENT_PASS\n')==1 and not any(counts.values())
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,status=status,native_bus_event_reply_pass=passed,cleanup_samples=samples,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),systemd_private_bus_pass=False,full_init_boot_pass=False)
 runtime.write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(log);print(stderr.read_text())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
