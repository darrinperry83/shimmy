#!/usr/bin/env python3
"""Run the hash-verified Linux signal fixture on the current audited VM kernel."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'installer'))
from vm_volume import ABI,rpc
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit

OUT=ABI/'out/queued-signals'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json')
                if json.loads(p.read_text())['kernel_uuid']==uuid]
    if len(candidates)!=1:raise ValueError('live VM must match one current candidate')
    source=audit(candidates[0])
    fixture=json.loads((OUT/'verification.json').read_text())
    if not fixture['linux_reference_pass']:raise ValueError('Linux signal reference required')
    for name,key in [('signal-probe','linux_elf_sha256'),('signal-run','native_supervisor_sha256')]:
        if digest(OUT/name)!=fixture[key]:raise ValueError('signal fixture changed')
        deploy(OUT/name,'/Library/RDXNU-P0/queued-'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/queued-'+name)
    env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
    result=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80',
        '/Library/RDXNU-P0/queued-signal-run','/Library/RDXNU-P0/queued-signal-probe'],env=env,
        stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=30)
    stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log';stdout.write_bytes(result.stdout);stderr.write_bytes(result.stderr)
    passed=result.returncode==0 and result.stdout.count(b'LINUX_BLOCKED_SIGNAL_QUEUE_PASS\n')==1 and result.stdout.count(b'NATIVE_QUEUED_SIGNAL_CONTROL_PASS\n')==1 and result.stdout.count(b'XNU_QUEUED_SIGNAL_UNSUPPORTED_CONTROLS_PASS\n')==1
    report=dict(kernel_uuid=uuid,fixture=fixture,source_audit=source,supervisor_status=result.returncode,
        xnu_blocked_signal_queue_core_pass=passed,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),
        full_signal_abi_pass=False,full_job_control_pass=False,full_init_boot_pass=False)
    (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2));print(result.stdout.decode(errors='replace'));print(result.stderr.decode(errors='replace'))
    if not passed:raise SystemExit(1)
if __name__=='__main__':main()
