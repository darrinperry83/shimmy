#!/usr/bin/env python3
"""Require identical Linux service-IPC fixtures on an audited VM kernel."""
import argparse,hashlib,json,os,subprocess,sys,time
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/sockets-streams'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    global OUT
    parser=argparse.ArgumentParser(description=__doc__);group=parser.add_mutually_exclusive_group();group.add_argument('--teardown',action='store_true');group.add_argument('--foreign',action='store_true');group.add_argument('--service',action='store_true');group.add_argument('--event-state',action='store_true');args=parser.parse_args()
    probe_source=ABI/'sockets'/('zero_events_probe.c' if args.event_state else 'service_probe.c' if args.service else 'foreign_probe.c' if args.foreign else 'stream_teardown_probe.c' if args.teardown else 'stream_probe.c')
    if args.teardown:OUT=ABI/'out/sockets-streams-teardown'
    if args.foreign:OUT=ABI/'out/sockets-streams-foreign'
    if args.service:OUT=ABI/'out/sockets-service'
    if args.event_state:OUT=ABI/'out/sockets-event-state'
    uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
    candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
    if len(candidates)!=1:raise ValueError('live UUID must match exactly one current build')
    source=audit(candidates[0]);fixture=json.loads((OUT/'verification.json').read_text())
    if not source['all_compiled_overlays_match'] or not source['source_restored']:raise ValueError('source audit failed')
    # A failed run must never leave an older successful runtime report current.
    runtime_path=OUT/'runtime-verification.json'
    runtime_path.write_text(json.dumps(dict(kernel_uuid=uuid,native_service_stream_ipc_pass=False,native_foreign_stream_refusal_pass=False,status='running',dbus_pass=False,full_init_boot_pass=False),indent=2)+'\n')
    if args.foreign:
        if not fixture.get('native_boundary_fixture') or fixture['linux_reference_pass']:raise ValueError('native-only boundary fixture required')
    elif not fixture['linux_reference_pass']:raise ValueError('Linux IPC reference required')
    for path,key in [(OUT/'streams-probe','linux_elf_sha256'),(OUT/'streams-run','native_supervisor_sha256'),(probe_source,'probe_source_sha256'),(ABI/'sockets/run.c','supervisor_source_sha256')]:
        if digest(path)!=fixture[key]:raise ValueError('fixture changed: '+str(path))
    if (args.teardown or args.foreign or args.service or args.event_state) and digest(ABI/'sockets/stream_probe.c')!=fixture['included_probe_source_sha256']:raise ValueError('included IPC source changed')
    with volume_lock():
        ensure_root_idle()
        for name in ['streams-probe','streams-run']:
            deploy(OUT/name,'/Library/RDXNU-P0/'+name);rpc('/bin/chmod','755','/Library/RDXNU-P0/'+name)
        env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm');results=[]
        for mode in [[],['nonroot']]:
            command=[str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80','/Library/RDXNU-P0/streams-run','/Library/RDXNU-P0/streams-probe',*(['foreign'] if args.foreign else []),*mode]
            mode_name='nonroot' if mode else 'root'
            stdout_path=OUT/(mode_name+'-live-stdout.log');stderr_path=OUT/(mode_name+'-live-stderr.log')
            try:
                with stdout_path.open('wb') as output,stderr_path.open('wb') as errors:
                    result=subprocess.run(command,env=env,stdout=output,stderr=errors,timeout=30)
            except subprocess.TimeoutExpired:
                runtime_path.write_text(json.dumps(dict(kernel_uuid=uuid,native_service_stream_ipc_pass=False,native_foreign_stream_refusal_pass=False,status='timeout',mode=mode_name,stdout_sha256=digest(stdout_path),stderr_sha256=digest(stderr_path),dbus_pass=False,full_init_boot_pass=False),indent=2)+'\n')
                raise
            result.stdout=stdout_path.read_bytes();result.stderr=stderr_path.read_bytes();results.append(result)
            if result.returncode:break
        stdout=OUT/'vm-stdout.log';stderr=OUT/'vm-stderr.log'
        stdout.write_bytes(b''.join(r.stdout for r in results));stderr.write_bytes(b''.join(r.stderr for r in results))
        keys=['rdxnu_linux_domains_live','rdxnu_memfd_live','rdxnu_socket_live','rdxnu_abstract_live','rdxnu_linux_mm_live','rdxnu_linux_vfork_live','rdxnu_pidfd_live','rdxnu_fscontexts_live','rdxnu_detached_mounts','rdxnu_mount_cleanup_pending']
        samples=[];started=time.monotonic()
        while True:
            counts={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in keys};samples.append(dict(elapsed_seconds=time.monotonic()-started,counts=counts))
            if not any(counts.values()) or time.monotonic()-started>6:break
            time.sleep(.1)
    marker=b'XNU_FOREIGN_STREAM_REFUSAL_PASS\n' if args.foreign else b'LINUX_SERVICE_STREAM_IPC_PASS\n'
    passed=len(results)==2 and all(r.returncode==0 and r.stdout.count(marker)==1 and r.stdout.count(b'NATIVE_SOCKET_CONTROL_PASS\n')==1 and r.stdout.count(b'NATIVE_STREAM_RIGHTS_CONTROL_PASS\n')==1 and (not args.event_state or r.stdout.count(b'LINUX_SOCKET_ZERO_INTEREST_HUP_ONESHOT_PASS\n')==1) and (not args.service or r.stdout.count(b'LINUX_NATIVE_SERVICE_PRIMITIVES_PASS\n')==1) and (not args.foreign or r.stdout.count(b'NATIVE_FOREIGN_LISTENER_EMPTY_PASS\n')==1) for r in results) and not any(counts.values())
    report=dict(kernel_uuid=uuid,source_audit=source,process_exit_teardown=args.teardown,fixture=fixture,statuses=[r.returncode for r in results],native_service_stream_ipc_pass=passed,cleanup_samples=samples,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),dbus_pass=False,full_init_boot_pass=False)
    if args.foreign:report['native_service_stream_ipc_pass']=False;report['native_foreign_stream_refusal_pass']=passed
    (OUT/'runtime-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(stdout.read_text());print(stderr.read_text())
    if not passed:raise SystemExit(1)
if __name__=='__main__':main()
