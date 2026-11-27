#!/usr/bin/env python3
"""Exercise unix_datagram on the audited disposable VMAPPLE kernel only."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/sockets'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live VM must match one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference required')
 for name,key in [('sockets-probe','linux_elf_sha256'),('sockets-run','native_supervisor_sha256'),('sockets-constraints','constraints_elf_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('sockets fixture changed')
  deploy(OUT/name,'/Library/RDXNU-P0/'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/'+name)
 env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
 result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/sockets-run','/Library/RDXNU-P0/sockets-probe'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30)
 limits=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/sockets-run','/Library/RDXNU-P0/sockets-constraints'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30) if result.returncode==0 else subprocess.CompletedProcess([],125,b'',b'SOCKET_CONSTRAINTS_SKIPPED_AFTER_CORE_FAILURE\n')
 nonroot=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/sockets-run','/Library/RDXNU-P0/sockets-probe','nonroot'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30) if result.returncode==0 and limits.returncode==0 else subprocess.CompletedProcess([],125,b'',b'SOCKETS_NONROOT_SKIPPED_AFTER_FAILURE\n')
 stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(result.stdout+limits.stdout+nonroot.stdout);stderr.write_bytes(result.stderr+limits.stderr+nonroot.stderr)
 native_control=all(part.returncode==0 and part.stdout.count(b'NATIVE_DATAGRAM_PEER_CLOSE_CONTROL_PASS\n')==1 for part in (result,limits,nonroot))
 pair_pass=all(part.returncode==0 and part.stdout.count(b'LINUX_UNIX_DATAGRAM_PAIR_PASS\n')==1 for part in (result,limits,nonroot))
 passed=result.returncode==0 and result.stdout.count(b'LINUX_UNIX_DATAGRAM_CORE_PASS\n')==1 and result.stdout.count(b'NATIVE_SOCKET_CONTROL_PASS\n')==1
 boundary=limits.returncode==0 and limits.stdout.count(b'LINUX_UNIX_DATAGRAM_CORE_PASS\n')==1 and limits.stdout.count(b'XNU_SOCKET_BOUNDARIES_PASS\n')==1
 unprivileged=nonroot.returncode==0 and nonroot.stdout.count(b'LINUX_UNIX_DATAGRAM_CORE_PASS\n')==1 and nonroot.stdout.count(b'NATIVE_SOCKET_CONTROL_PASS\n')==1
 live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_socket_live')) if passed and boundary and unprivileged else None
 report=dict(native_darwin_peer_close_control_pass=native_control,xnu_datagram_pair_core_pass=pair_pass,nonroot_status=nonroot.returncode,xnu_unprivileged_datagram_pass=unprivileged,native_socket_live_after_cleanup=live,kernel_uuid=uuid,fixture=fixture,source_audit=source,supervisor_status=result.returncode,constraints_status=limits.returncode,xnu_unix_datagram_core_pass=passed,xnu_sockets_constraints_pass=boundary,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_process_abi_pass=False,full_init_boot_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not (passed and boundary and unprivileged and pair_pass and native_control and live==0):raise SystemExit(1)
if __name__=='__main__':main()
