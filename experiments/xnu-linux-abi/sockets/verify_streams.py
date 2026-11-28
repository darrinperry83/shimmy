#!/usr/bin/env python3
"""Compare the complete service stream/rights transport fixture on real Linux."""
import argparse,hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/sockets-streams'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def run(argv):
    r=subprocess.run(list(map(str,argv)),stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=60)
    if r.returncode:raise RuntimeError(r.stdout)
    return r.stdout
def main():
    global OUT
    parser=argparse.ArgumentParser(description=__doc__);group=parser.add_mutually_exclusive_group();group.add_argument('--teardown',action='store_true');group.add_argument('--foreign',action='store_true');group.add_argument('--service',action='store_true');group.add_argument('--event-state',action='store_true');args=parser.parse_args()
    source=HERE/('zero_events_probe.c' if args.event_state else 'service_probe.c' if args.service else 'foreign_probe.c' if args.foreign else 'stream_teardown_probe.c' if args.teardown else 'stream_probe.c')
    if args.teardown:OUT=ABI/'out/sockets-streams-teardown'
    if args.foreign:OUT=ABI/'out/sockets-streams-foreign'
    if args.service:OUT=ABI/'out/sockets-service'
    if args.event_state:OUT=ABI/'out/sockets-event-state'
    OUT.mkdir(exist_ok=True)
    run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-c',source,'-o',OUT/'probe.o'])
    run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'probe.o','-o',OUT/'streams-probe'])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'run.c','-o',OUT/'streams-run'])
    if args.foreign:
        report=dict(native_boundary_fixture=True,linux_reference_pass=False,linux_elf_sha256=digest(OUT/'streams-probe'),native_supervisor_sha256=digest(OUT/'streams-run'),probe_source_sha256=digest(source),included_probe_source_sha256=digest(HERE/'stream_probe.c'),supervisor_source_sha256=digest(HERE/'run.c'),native_runtime_pass=False,dbus_pass=False,full_init_boot_pass=False)
        (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));return
    probe='/work/'+str((OUT/'streams-probe').relative_to(ABI))
    log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work:ro',IMAGE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/sockets/run.c -o /tmp/streams-run && /tmp/streams-run '+probe+' && /tmp/streams-run '+probe+' nonroot'])
    if args.event_state and log.count('LINUX_SOCKET_ZERO_INTEREST_HUP_ONESHOT_PASS\n')!=2:raise ValueError(log)
    if (args.service and log.count('LINUX_NATIVE_SERVICE_PRIMITIVES_PASS\n')!=2) or log.count('LINUX_SERVICE_STREAM_IPC_PASS\n')!=2 or log.count('NATIVE_SOCKET_CONTROL_PASS\n')!=2:raise ValueError(log)
    (OUT/'linux-reference.log').write_text(log)
    kernel=run(['docker','run','--rm','--network','none',IMAGE,'uname','-r']).strip()
    report=dict(linux_reference_pass=True,linux_reference_kernel=kernel,linux_image=IMAGE,linux_elf_sha256=digest(OUT/'streams-probe'),native_supervisor_sha256=digest(OUT/'streams-run'),probe_source_sha256=digest(source),included_probe_source_sha256=digest(HERE/'stream_probe.c'),supervisor_source_sha256=digest(HERE/'run.c'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_runtime_pass=False,dbus_pass=False,full_init_boot_pass=False)
    (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
