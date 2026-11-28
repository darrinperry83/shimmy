#!/usr/bin/env python3
"""Run the current VM contracts in order and retain evidence, including failures."""
import argparse
import hashlib
import json
import plistlib
from pathlib import Path
import subprocess
import sys
import time

ABI=Path(__file__).resolve().parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc
sys.path.insert(0,str(ABI))
from audit_personality import audit

CASES=[
 ('stackmap',['stackmap/diagnose_vm.py']),
 ('ambient',['ambient/diagnose_vm.py']),
 ('resolver-capabilities',['ambient/verify_resolver.py','--vm']),
 ('selfsignal',['selfsignal/diagnose_vm.py']),
 ('sockets',['sockets/diagnose_vm.py']),
 ('threads',['threads/verify.py','--vm']),
 ('seccomp',['seccomp/verify.py','--vm']),
 ('service-ipc',['sockets/diagnose_streams_vm.py']),
 ('service-ipc-teardown',['sockets/diagnose_streams_vm.py','--teardown']),
 ('service-ipc-boundary',['sockets/diagnose_streams_vm.py','--foreign']),
 ('lifecycle',['lifecycle/diagnose_vm.py']),
 ('memfd',['memfd/diagnose_vm.py']),
 ('access',['access/diagnose_vm.py']),
 ('timers',['timers/diagnose_vm.py']),
 ('topology',['cgroup/diagnose_vm.py','--mount-topology']),
 ('inotify',['cgroup/diagnose_vm.py','--notifications']),
 ('inotify-close',['inotify/diagnose_close_vm.py']),
 ('oom-policy',['service_boot/diagnose_oom_vm.py']),
 ('exec-policy',['service_boot/verify_exec_policy.py','--native']),
 ('mountapi',['mountapi/diagnose_vm.py']),
 ('mount-visible',['mountnotify/diagnose_vm.py','--visibility-only']),
 ('mount-priority',['mountnotify/diagnose_vm.py']),
 ('mount-priority-epoll',['mountnotify/diagnose_vm.py','--epoll']),
 ('mount-new-visible',['mountnotify/diagnose_vm.py','--visibility-only','--new-api']),
 ('mount-new-priority',['mountnotify/diagnose_vm.py','--new-api']),
 ('mount-new-priority-epoll',['mountnotify/diagnose_vm.py','--epoll','--new-api']),
 ('nested-epoll',['reactor/diagnose_nested_vm.py']),
 ('mount-edge',['mountnotify/diagnose_edge_vm.py']),
 ('mount-new-edge',['mountnotify/diagnose_edge_vm.py','--new-api']),
 ('mount-library',['mountnotify/diagnose_libmount_vm.py']),
 ('ppoll-mask',['events/diagnose_ppoll_mask_vm.py']),
 ('queue',['signals/diagnose_queued_vm.py']),
 ('signals',['signals/diagnose_vm.py']),
 ('signal-pstate',['signals/diagnose_pstate_vm.py']),
 ('mm',['vfork/diagnose_vm.py','--mm-only']),
 ('entry',['entry/diagnose_vm.py']),
 ('fdcleanup',['fdcleanup/diagnose_vm.py']),
 ('service-setup',['service_setup/diagnose_vm.py']),
 ('identity',['service_setup/diagnose_identity_vm.py']),
 ('procstat',['procstat/diagnose_vm.py']),
 ('procidentity',['procidentity/diagnose_vm.py']),
 ('service-primitives',['sockets/diagnose_streams_vm.py','--service']),
 ('service-zero-interest',['sockets/diagnose_streams_vm.py','--event-state']),
 ('service-peer-bus',['service_boot/diagnose_events_vm.py']),
 ('pidfd',['pidfd/diagnose_vm.py']),
 ('console-bootstrap',['init/diagnose_console_bootstrap_vm.py']),
 ('systemd',['installer/diagnose_vm_root.py','--console']),
 ('tty',['installer/diagnose_vm_tty.py','--job-control']),
]
if len({name for name,_ in CASES})!=len(CASES):raise ValueError('qualification case names must be unique')

def digest(path):
 with path.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def main():
 parser=argparse.ArgumentParser(description=__doc__)
 parser.add_argument('staged_name')
 parser.add_argument('--boot-timeout',type=int,default=120)
 parser.add_argument('--enable-vfork',action='store_true',help='qualify experimental shared-map spawn and restore its previous gate')
 args=parser.parse_args()
 if args.boot_timeout<0 or args.boot_timeout>600:parser.error('boot timeout must be 0..600')
 import re
 if not re.fullmatch(r'[a-z0-9-]+',args.staged_name):parser.error('invalid stage')
 previous=None;target=None
 if args.enable_vfork:
  previous=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork').decode().strip()
  rpc('/usr/sbin/sysctl','-w','kern.rdxnu_linux_vfork=1')
 try:target=qualify(args)
 finally:
  if previous is not None:
   rpc('/usr/sbin/sysctl','-w','kern.rdxnu_linux_vfork='+previous)
   restored=rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork').decode().strip()==previous
   target=target or getattr(args,'qualification_target',None)
   if target is not None and (target/'report.json').exists():
    path=target/'report.json';report=json.loads(path.read_text())
    report['experimental_vfork_previous_value']=int(previous)
    report['experimental_vfork_gate_restored']=restored
    path.write_text(json.dumps(report,indent=2)+'\n')
   if not restored:raise RuntimeError('experimental spawn gate did not restore')

def qualify(args):
 staged_path=ABI/'out/vmapple/results'/f'{args.staged_name}-staged.json'
 import re
 staged=json.loads(staged_path.read_text())
 uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
 if staged['kernel_uuid']!=uuid:raise ValueError('live kernel does not match stage')
 candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
 if len(candidates)!=1:raise ValueError('expected one matching candidate')
 source=audit(candidates[0])
 if not source['all_compiled_overlays_match'] or not source['source_restored']:raise ValueError('source audit failed')
 target=ABI/'out/qualification'/str(time.time_ns());target.mkdir(parents=True)
 args.qualification_target=target
 report=dict(kernel_uuid=uuid,staged_name=args.staged_name,source_audit=source,experimental_vfork_enabled=bool(int(rpc('/usr/sbin/sysctl','-n','kern.rdxnu_linux_vfork'))),cases={},contracts_pass=False,full_init_boot_pass=False,physical_hardware_pass=False)
 def save():
  (target/'report.json').write_text(json.dumps(report,indent=2)+'\n')
 def run(name,argv):
  path=target/(name+'.log')
  with path.open('wb') as f:
   try:r=subprocess.run([sys.executable,*map(str,argv)],stdout=f,stderr=subprocess.STDOUT,timeout=240)
   except subprocess.TimeoutExpired:r=None
  status=r.returncode if r else 124
  report['cases'][name]=dict(status=status,log_sha256=digest(path))
  # Keep the JSON prefix separately; trailing console text is intentionally raw.
  try:
   data=json.JSONDecoder().raw_decode(path.read_text())[0]
   if data.get('kernel_uuid') not in (None,uuid):raise ValueError('runtime UUID mismatch')
   (target/(name+'.json')).write_text(json.dumps(data,indent=2)+'\n')
  except json.JSONDecodeError:data=None
  save();print(name,status,flush=True)
  return status,data
 # Run the staged suite once. launchctl submit creates a restarting job and
 # can overwrite the first failure before the host observes it.
 replay_label=None
 boot=ABI/'out/vmapple/results'/f'{args.staged_name}-boot.log'
 try:
  if staged.get('boot_tests_deferred'):
   label='org.rdxnu.qualification-'+args.staged_name
   complete=boot.exists() and 'XNU_INTERP_PERSONALITY_PASS' in boot.read_text()
   if not complete:
    from start_vm_tty import deploy
    try:rpc('/bin/launchctl','list',label)
    except RuntimeError:pass
    else:rpc('/bin/launchctl','remove',label)
    status_path='/Volumes/My Shared Files/results/'+args.staged_name+'-replay-status'
    status_file=boot.with_name(args.staged_name+'-replay-status')
    rpc('/bin/rm','-f',status_path)
    command=('/bin/sh /Library/RDXNU-P0/'+args.staged_name+'-boot.sh '+uuid+
             '; result=$?; printf "%s\\n" "$result" > "'+status_path+'"; exit "$result"')
    plist=target/'startup-replay.plist'
    plist.write_bytes(plistlib.dumps(dict(Label=label,ProgramArguments=['/bin/sh','-c',command],RunAtLoad=True,KeepAlive=False)))
    remote='/Library/RDXNU-P0/'+label+'.plist'
    deploy(plist,remote)
    rpc('/bin/launchctl','load',remote)
    replay_label=label
    report['startup_suite_replayed']=True;save()
  deadline=time.monotonic()+args.boot_timeout
  while not boot.exists() or 'XNU_INTERP_PERSONALITY_PASS' not in boot.read_text():
   if replay_label and status_file.exists():
    code=status_file.read_text().strip()
    report['startup_replay_exit_status']=code
    if boot.exists():
     (target/'startup-first-failure.log').write_bytes(boot.read_bytes())
    save()
    raise RuntimeError('startup replay exited '+code+' before completion; evidence at '+str(target))
   if time.monotonic()>=deadline:raise RuntimeError('boot did not finish; evidence at '+str(target))
   time.sleep(.2)
  status,_=run('startup',[ABI/'startup/verify_runtime.py',args.staged_name])
  if status:raise RuntimeError('startup failed; evidence at '+str(target))
 finally:
  if replay_label:
   rpc('/bin/launchctl','remove',replay_label)
   report['startup_replay_job_removed']=True;save()
 # Root-dependent fixtures require the recorded APFS volume after every reboot.
 status,_=run('volume',[ABI/'installer/vm_volume.py','--mount'])
 if status:raise RuntimeError('installer root preparation failed; evidence at '+str(target))
 if args.enable_vfork:
  status,_=run('vfork',[ABI/'vfork/diagnose_vm.py','--enable-vfork'])
  if status:raise RuntimeError('shared-map spawn failed; evidence at '+str(target))
 for name,argv in CASES:
  status,data=run(name,[ABI/argv[0],*argv[1:]])
  if status:raise RuntimeError(name+' failed; evidence at '+str(target))
  if name=='systemd':
   # Zero from this diagnostic only means cleanup, never boot success.
   text=(target/'systemd.log').read_text()
   match=re.search(r'XNU_PID1_MANAGER_ATTEMPT status=(\d+)',text)
   wait_status=int(match[1]) if match else None
   report['manager_wait_status']=wait_status
   report['manager_crashed']=wait_status is None or (wait_status&127) not in (0,9)
   report['manager_exit_expected']=wait_status in (0,9)
   if not data or not data['diagnostic_cleanup_pass']:raise RuntimeError('manager cleanup failed')
   save()
 if args.enable_vfork:
  status,data=run('systemd-login',[ABI/'service_setup/diagnose_login_vm.py'])
  if status or not data or not data['native_systemd_getty_login_restart_pass']:
   raise RuntimeError('systemd login/restart failed; evidence at '+str(target))
  report['native_systemd_getty_login_restart_pass']=True;save()
 # Descendants and native final releases may outlive the diagnostic leader.
 # Keep every observed count and require convergence within a bounded window;
 # never rerun a failed contract or hide a persistent live object.
 keys=('kern.rdxnu_linux_domains_live','kern.rdxnu_pid_namespaces_live','kern.rdxnu_memfd_live','kern.rdxnu_socket_live','kern.rdxnu_abstract_live','kern.rdxnu_linux_mm_live','kern.rdxnu_linux_vfork_live','kern.rdxnu_pidfd_live','kern.rdxnu_fscontexts_live','kern.rdxnu_detached_mounts','kern.rdxnu_mount_cleanup_pending','kern.rdxnu_owned_mounts_live','kern.rdxnu_mountinfo_live','kern.rdxnu_seccomp_live')
 cleanup_start=time.monotonic();samples=[]
 while True:
  live={k:int(rpc('/usr/sbin/sysctl','-n',k)) for k in keys}
  samples.append(dict(elapsed_seconds=time.monotonic()-cleanup_start,counts=live))
  if not any(live.values()) or time.monotonic()-cleanup_start>=5:break
  time.sleep(0.1)
 report['cleanup_samples']=samples
 report['cleanup_counts']=live
 report['contracts_pass']=not any(live.values()) and report['manager_exit_expected']
 save()
 print('Evidence:',target,flush=True)
 if not report['contracts_pass']:raise SystemExit(1)
 return target

if __name__=='__main__':main()
