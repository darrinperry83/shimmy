#!/usr/bin/env python3
"""Stress unchanged Arch Bash job control in isolated native Linux domains."""
import argparse,hashlib,json,os,subprocess,sys,time
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,verify,container,MANIFEST,TARGET
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/terminal'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 parser=argparse.ArgumentParser(description=__doc__)
 parser.add_argument('--iterations',type=int,default=20)
 parser.add_argument('--mode',choices=('both','default','experimental'),default='both')
 args=parser.parse_args()
 if not 1<=args.iterations<=1000:parser.error('iterations must be 1..1000')
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('live kernel must match exactly one current candidate')
 source=audit(candidates[0]);fixture=json.loads((OUT/'session-verification.json').read_text())
 if not fixture['linux_reference_pass']:raise ValueError('original Arch Linux reference required')
 for name,key in [('session-jobs','linux_job_control_elf_sha256'),('session-run','native_supervisor_sha256')]:
  if digest(OUT/name)!=fixture[key]:raise ValueError('fixture changed: '+name)
 target=OUT/'job-stress'/str(time.time_ns());target.mkdir(parents=True)
 report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,requested_iterations=args.iterations,mode=args.mode,cases=[],native_arch_job_control_stress_pass=False,full_job_control_pass=False,physical_keyboard_input_pass=False,full_init_boot_pass=False)
 def save():(target/'report.json').write_text(json.dumps(report,indent=2)+'\n')
 save();env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
 with volume_lock():
  ensure_root_idle();verify(json.loads(MANIFEST.read_text()),container())
  deploy(OUT/'session-jobs',TARGET+'/usr/bin/rdxnu-tty-session');deploy(OUT/'session-run','/Library/RDXNU-P0/job-stress-run')
  rpc('/bin/chmod','755',TARGET+'/usr/bin/rdxnu-tty-session','/Library/RDXNU-P0/job-stress-run')
  initial=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_badframes');(target/'badframes-before.log').write_bytes(initial)
  previous=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork').decode().strip();report['previous_spawn_gate']=int(previous)
  try:
   for i in range(args.iterations):
    mode=i%2 if args.mode=='both' else int(args.mode=='experimental')
    rpc('/usr/sbin/sysctl','-w','kern.rdxnu_linux_vfork='+str(mode))
    command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/job-stress-run',TARGET]
    try:r=subprocess.run(command,env=env,capture_output=True,timeout=45);status=r.returncode;stdout=r.stdout;stderr=r.stderr
    except subprocess.TimeoutExpired as error:status=124;stdout=error.stdout or b'';stderr=error.stderr or b''
    passed=status==0 and stdout.count(b'ARCH_TTY_JOB_CONTROL_CORE_PASS\n')==1 and stdout.count(b'TTY_SESSION_MOUNT_CLEANUP_PASS\n')==1
    (target/f'{i:04}-stdout.log').write_bytes(stdout);(target/f'{i:04}-stderr.log').write_bytes(stderr)
    report['cases'].append(dict(index=i,experimental_spawn=bool(mode),status=status,passed=passed,stdout_sha256=hashlib.sha256(stdout).hexdigest(),stderr_sha256=hashlib.sha256(stderr).hexdigest()))
    save();print('job-control',i,'spawn',mode,'status',status,flush=True)
    if not passed:break
  finally:
   rpc('/usr/sbin/sysctl','-w','kern.rdxnu_linux_vfork='+previous)
   report['spawn_gate_restored']=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork').decode().strip()==previous;save()
  final=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_badframes');(target/'badframes-after.log').write_bytes(final)
  report['no_new_rejected_signal_frames']=final==initial
  keys=('kern.rdxnu_linux_domains_live','kern.rdxnu_linux_mm_live','kern.rdxnu_linux_vfork_live','kern.rdxnu_pidfd_live')
  started=time.monotonic();samples=[]
  while True:
   counts={key:int(rpc('/usr/sbin/sysctl','-n',key)) for key in keys}
   samples.append(dict(elapsed_seconds=time.monotonic()-started,counts=counts))
   if not any(counts.values()) or time.monotonic()-started>=5:break
   time.sleep(.1)
  report['cleanup_samples']=samples;report['cleanup_counts']=counts
 report['native_arch_job_control_stress_pass']=len(report['cases'])==args.iterations and all(c['passed'] for c in report['cases']) and report['spawn_gate_restored'] and report['no_new_rejected_signal_frames'] and not any(counts.values())
 save();print('Evidence:',target,flush=True)
 if not report['native_arch_job_control_stress_pass']:raise SystemExit(1)
if __name__=='__main__':main()
