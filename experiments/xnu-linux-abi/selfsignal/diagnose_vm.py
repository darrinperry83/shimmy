#!/usr/bin/env python3
"""Exercise current-thread Linux signals on the audited disposable VM kernel."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/selfsignal'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def execute(env,probe,nonroot=False):
 command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/selfsignal-run','/Library/RDXNU-P0/'+probe]+(['nonroot'] if nonroot else [])
 try:return subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30)
 except subprocess.TimeoutExpired as error:return subprocess.CompletedProcess(command,124,error.stdout or b'',(error.stderr or b'')+b'SELF_SIGNAL_RPC_TIMEOUT\n')
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live VM must match exactly one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference required')
 for name,key in [('selfsignal-probe','linux_elf_sha256'),('selfsignal-run','native_supervisor_sha256'),('selfsignal-constraints','constraints_elf_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('selfsignal fixture changed')
  deploy(OUT/name,'/Library/RDXNU-P0/'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/'+name)
 env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
 result=execute(env,'selfsignal-probe')
 skipped=lambda:subprocess.CompletedProcess([],125,b'',b'SELF_SIGNAL_CASE_SKIPPED_AFTER_FAILURE\n')
 limits=execute(env,'selfsignal-constraints') if result.returncode==0 else skipped()
 nonroot=execute(env,'selfsignal-probe',True) if result.returncode==0 and limits.returncode==0 else skipped()
 cases=[result,limits,nonroot]
 stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(b''.join(r.stdout for r in cases));stderr.write_bytes(b''.join(r.stderr for r in cases))
 passed=all(r.returncode==0 and r.stdout.count(b'LINUX_SELF_SIGNAL_CORE_PASS\n')==1 and r.stdout.count(b'NATIVE_SELF_SIGNAL_CONTROL_PASS\n')==1 for r in cases)
 boundary=limits.returncode==0 and limits.stdout.count(b'XNU_SELF_SIGNAL_BOUNDARIES_PASS\n')==1
 live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_domains_live')) if passed and boundary else None
 report=dict(kernel_uuid=uuid,fixture=fixture,source_audit=source,supervisor_status=result.returncode,constraints_status=limits.returncode,nonroot_status=nonroot.returncode,xnu_self_signal_core_pass=passed,xnu_self_signal_boundaries_pass=boundary,native_domains_after_cleanup=live,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_thread_signal_abi_pass=False,full_init_boot_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not (passed and boundary and live==0):raise SystemExit(1)
if __name__=='__main__':main()
