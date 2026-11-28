#!/usr/bin/env python3
"""Require original systemd getty, login, system bus and locale1 activation."""
import hashlib,json,os,subprocess,sys,time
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
 for path,key in [(ABI/'pid/manager.c','login_supervisor_source_sha256'),(ABI/'service_setup/login_exercise.h','login_exercise_source_sha256'),(OUT/'login-run','native_login_supervisor_sha256')]:
  if digest(path)!=fixture[key]:raise ValueError('fixture changed: '+str(path))
 pid=json.loads((ABI/'out/pid/verification.json').read_text());probe=ABI/'out/pid/pid-probe'
 if digest(probe)!=pid['linux_elf_sha256']:raise ValueError('manager entry fixture changed')
 with volume_lock():
  ensure_root_idle();volume=json.loads(MANIFEST.read_text());verify(volume,container())
  if int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork'))!=1:raise ValueError('systemd spawn acceptance requires the explicit experimental gate')
  deploy(probe,TARGET+'/usr/bin/pid-probe');deploy(OUT/'login-run','/Library/RDXNU-P0/login-run')
  rpc('/bin/chmod','755',TARGET+'/usr/bin/pid-probe','/Library/RDXNU-P0/login-run')
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
  command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/login-run',TARGET,'console']
  stdout=OUT/'login-vm-stdout.log';stderr=OUT/'login-vm-stderr.log'
  with stdout.open('wb') as output,stderr.open('wb') as errors:
   r=subprocess.run(command,env=env,stdout=output,stderr=errors,timeout=75)
  captured=stdout.read_bytes()
  samples=[];started=time.monotonic()
  while True:
   resources={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in ('rdxnu_linux_domains_live','rdxnu_memfd_live','rdxnu_socket_live','rdxnu_linux_mm_live','rdxnu_pidfd_live','rdxnu_linux_vfork_live','rdxnu_fscontexts_live','rdxnu_detached_mounts','rdxnu_mount_cleanup_pending')}
   samples.append(dict(elapsed_seconds=time.monotonic()-started,**resources))
   if not any(resources.values()) or time.monotonic()-started>6:break
   time.sleep(.1)
 bus_reply=captured.count(b'RDXNU_SYSTEMD_BUS_REPLY')==1
 locale_reply=captured.count(b'RDXNU_SYSTEMD_LOCALE_REPLY')==1
 passed=r.returncode==0 and captured.count(b'XNU_SYSTEMD_GETTY_LOGIN_RESTART_PASS\n')==1 and captured.count(b'Executing: /usr/bin/agetty ')>=2 and not any(resources.values())
 report=dict(kernel_uuid=uuid,volume_uuid=volume['volume_uuid'],source_audit=source,fixture=fixture,status=r.returncode,native_systemd_getty_login_restart_pass=passed,native_original_system_bus_pass=passed and bus_reply,native_original_locale1_activation_pass=passed and locale_reply,experimental_vfork_enabled=True,cleanup_samples=samples,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_init_boot_pass=False,installer_pass=False)
 (OUT/'login-runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text(errors='replace'));print(stderr.read_text(errors='replace'))
 if not (passed and bus_reply and locale_reply):raise SystemExit(1)
if __name__=='__main__':main()
