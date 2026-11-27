#!/usr/bin/env python3
"""Qualify root-only native console selection without controlling-terminal ownership."""
import hashlib,json,os,subprocess,sys,time
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,container
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/init/console-bootstrap'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 OUT.mkdir(parents=True,exist_ok=True)
 source=ABI/'init/console_bootstrap_probe.c';binary=OUT/'native-probe'
 subprocess.run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',str(source),'-o',str(binary)],check=True)
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live UUID must match exactly one current build')
 compiled=audit(candidates[0])
 with volume_lock():
  ensure_root_idle();container()
  remote='/Library/RDXNU-P0/console-bootstrap-probe';deploy(binary,remote);rpc('/bin/chmod','755',remote)
  env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
  r=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80',remote],capture_output=True,env=env,timeout=25)
  (OUT/'stdout.log').write_bytes(r.stdout);(OUT/'stderr.log').write_bytes(r.stderr)
  samples=[];started=time.monotonic()
  while True:
   live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_domains_live'));samples.append(dict(elapsed_seconds=time.monotonic()-started,live_domains=live))
   if not live or time.monotonic()-started>=5:break
   time.sleep(.1)
 passed=r.returncode==0 and all(r.stdout.count(f'CONSOLE_BOOTSTRAP_CASE {i} PASS\n'.encode())==1 for i in range(6)) and not live
 report=dict(kernel_uuid=uuid,source_audit=compiled,source_sha256=digest(source),native_probe_sha256=digest(binary),status=r.returncode,native_console_bootstrap_pass=passed,cleanup_samples=samples,stdout_sha256=digest(OUT/'stdout.log'),stderr_sha256=digest(OUT/'stderr.log'),full_init_boot_pass=False,systemd_getty_login_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(r.stdout.decode());print(r.stderr.decode())
 if not passed:raise SystemExit(1)
if __name__=='__main__':main()
