#!/usr/bin/env python3
"""Exercise memfd_serialization on the audited disposable VMAPPLE kernel only."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/memfd'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def execute(env,probe,nonroot=False):
 command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/memfd-run','/Library/RDXNU-P0/'+probe]
 if nonroot:command.append('nonroot')
 try:return subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30)
 except subprocess.TimeoutExpired as error:
  return subprocess.CompletedProcess(command,124,error.stdout or b'',(error.stderr or b'')+b'VM_MEMFD_RPC_TIMEOUT\n')
def main():
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live VM must match one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('Linux reference required')
 for name,key in [('memfd-probe','linux_elf_sha256'),('memfd-run','native_supervisor_sha256'),('memfd-constraints','constraints_elf_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('memfd fixture changed')
  deploy(OUT/name,'/Library/RDXNU-P0/'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/'+name)
 env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
 result=execute(env,'memfd-probe')
 limits=execute(env,'memfd-constraints') if result.returncode==0 else subprocess.CompletedProcess([],125,b'',b'MEMFD_CONSTRAINTS_SKIPPED_AFTER_CORE_FAILURE\n')
 nonroot=execute(env,'memfd-probe',True) if result.returncode==0 and limits.returncode==0 else subprocess.CompletedProcess([],125,b'',b'MEMFD_NONROOT_SKIPPED_AFTER_FAILURE\n')
 stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(result.stdout+limits.stdout+nonroot.stdout);stderr.write_bytes(result.stderr+limits.stderr+nonroot.stderr)
 passed=result.returncode==0 and result.stdout.count(b'LINUX_MEMFD_SERIALIZATION_PASS\n')==1 and result.stdout.count(b'LINUX_POSITIONED_IO_PASS\n')==1 and result.stdout.count(b'NATIVE_MEMFD_CONTROL_PASS\n')==1
 boundary=limits.returncode==0 and limits.stdout.count(b'LINUX_MEMFD_SERIALIZATION_PASS\n')==1 and limits.stdout.count(b'LINUX_POSITIONED_IO_PASS\n')==1 and limits.stdout.count(b'XNU_MEMFD_MAPPING_BOUNDARY_PASS\n')==1
 unprivileged=nonroot.returncode==0 and nonroot.stdout.count(b'LINUX_MEMFD_SERIALIZATION_PASS\n')==1 and nonroot.stdout.count(b'LINUX_POSITIONED_IO_PASS\n')==1 and nonroot.stdout.count(b'NATIVE_MEMFD_CONTROL_PASS\n')==1
 live=int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_memfd_live')) if passed and boundary and unprivileged else None
 native_control=result.stdout.count(b'NATIVE_POSITIONED_IO_CONTROL_PASS\n')==1
 report=dict(kernel_uuid=uuid,fixture=fixture,source_audit=source,supervisor_status=result.returncode,constraints_status=limits.returncode,nonroot_status=nonroot.returncode,native_memfd_live_after_cleanup=live,native_positioned_io_control_pass=native_control,native_memfd_objects_released=live==0,xnu_memfd_unprivileged_create_pass=unprivileged,xnu_memfd_serialization_core_pass=passed,xnu_positioned_io_core_pass=passed and result.stdout.count(b'LINUX_POSITIONED_IO_PASS\n')==1,xnu_memfd_mapping_boundary_pass=boundary,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),full_memfd_abi_pass=False,full_init_boot_pass=False)
 (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
 if not (passed and boundary and unprivileged and native_control and live==0):raise SystemExit(1)
if __name__=='__main__':main()
