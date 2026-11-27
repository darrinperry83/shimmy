#!/usr/bin/env python3
"""Build the core PID identity gate and run its pinned real-Linux PID 1 controls."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import uuid

HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/pid'
INIT=ABI/'out/init'
BASE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'


def run(args,check=True):
    result=subprocess.run(list(map(str,args)),text=True,stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT,timeout=90)
    if check and result.returncode:raise RuntimeError(result.stdout)
    return result


def reference(mode):
    name='rdxnu-pid-reference-'+uuid.uuid4().hex[:12]
    command=['/capture/pid-probe','2147483647','2147483646','/init/init-probe',
             'exit' if mode=='init-death' else 'normal','pid-view']
    if mode=='ordinary':command=['sh','-c','/capture/pid-probe 2147483647 2147483646 /init/init-probe normal pid-view; result=$?; exit "$result"']
    try:
        result=run(['docker','run','--name',name,'--network','none','--read-only',
                    '--cap-drop','ALL','--pids-limit','64','-v',f'{OUT}:/capture:ro',
                    '-v',f'{INIT}:/init:ro',BASE,*command],False)
        state=json.loads(run(['docker','inspect',name]).stdout)[0]['State']
        expected='PID_CHECK SC(172' if mode=='ordinary' else 'LINUX_PID_IDENTITY_PASS\n'+(
            'LINUX_INIT_EXIT_WITH_LIVE_CHILD\n' if mode=='init-death' else 'LINUX_INIT_LIFECYCLE_PASS\n')
        if result.returncode!=(180 if mode=='ordinary' else 0) or expected not in result.stdout or state['Running'] or state['OOMKilled']:
            raise RuntimeError(f'{mode} exit={result.returncode}\n{result.stdout}')
        (OUT/f'{mode}.log').write_text(result.stdout)
        return dict(mode=mode,exit_status=result.returncode,output=result.stdout,container_stopped=True,oom_killed=False)
    finally:run(['docker','rm','-f',name],False)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--linux-reference',action='store_true')
    args=parser.parse_args();OUT.mkdir(exist_ok=True)
    existing=json.loads((INIT/'verification.json').read_text())
    init_digest=hashlib.sha256((INIT/'init-probe').read_bytes()).hexdigest()
    if init_digest!=existing['linux_elf_sha256']:raise ValueError('init lifecycle ELF changed')
    run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin',
         '-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror',
         '-c',HERE/'probe.c','-o',OUT/'pid-probe.o'])
    run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none',
         '-static','-e','_start',OUT/'pid-probe.o','-o',OUT/'pid-probe'])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'run.c','-o',OUT/'pid-run'])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'manager.c','-o',OUT/'pid-manager-run'])
    report=dict(linux_elf_sha256=hashlib.sha256((OUT/'pid-probe').read_bytes()).hexdigest(),
                native_supervisor_sha256=hashlib.sha256((OUT/'pid-run').read_bytes()).hexdigest(),
                native_manager_supervisor_sha256=hashlib.sha256((OUT/'pid-manager-run').read_bytes()).hexdigest(),
                init_lifecycle_elf_sha256=init_digest,core_pid_identity_pass=False,
                complete_pid_namespace_pass=False,xnu_full_init_boot_pass=False,
                scope='Core PID 1 identity and original init lifecycle ELF. Linux reference uses unavailable alias/outside PIDs; native supervisor supplies real native alias and same-UID external-domain target. No procfs or complete init signal semantics qualification.')
    if args.linux_reference:report.update(linux_image=BASE,reference=[reference(mode) for mode in ('normal','ordinary','init-death')])
    (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))


if __name__=='__main__':main()
