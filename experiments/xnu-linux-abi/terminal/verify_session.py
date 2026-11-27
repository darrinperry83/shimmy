#!/usr/bin/env python3
"""Build Linux PTY sessions and native Apple console; run the real Arch reference."""
import argparse,hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/terminal'
BASE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def run(args):
    r=subprocess.run(list(map(str,args)),stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=90)
    if r.returncode:raise RuntimeError(r.stdout)
    return r.stdout

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--linux-reference',action='store_true');args=p.parse_args();OUT.mkdir(exist_ok=True)
    for name,extra in [('session-probe',[]),('session-live',['-DRD_TTY_INTERACTIVE']),('session-jobs',['-DRD_TTY_JOB_CONTROL'])]:
        run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18',*extra,'-O2','-Wall','-Wextra','-Werror','-c',HERE/'session_probe.c','-o',OUT/(name+'.o')])
        run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/(name+'.o'),'-o',OUT/name])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'session_run.c','-o',OUT/'session-run'])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'console.c',HERE/'native_hid.m','-framework','Foundation','-framework','IOKit','-framework','IOSurface','-framework','CoreGraphics','-framework','CoreFoundation','-o',OUT/'tty-console'])
    run(['codesign','--force','--sign','-','--entitlements',HERE/'hid-monitor-entitlements.plist',OUT/'tty-console'])
    checks={}
    for test in ('screen','keyboard'):
        exe=OUT/('test-'+test);run(['xcrun','clang','-O1','-g','-fsanitize=address,undefined','-Wall','-Wextra','-Werror',HERE/('test_'+test+'.c'),'-o',exe]);checks[test]=run([exe])
    report=dict(linux_session_elf_sha256=digest(OUT/'session-probe'),linux_live_session_elf_sha256=digest(OUT/'session-live'),linux_job_control_elf_sha256=digest(OUT/'session-jobs'),native_supervisor_sha256=digest(OUT/'session-run'),native_console_sha256=digest(OUT/'tty-console'),sanitizer_checks=checks,linux_reference_pass=False,native_shell_pass=False,full_job_control_pass=False,keyboard_input_pass=False)
    if args.linux_reference:
        artifact=json.loads((ABI/'installer/evidence.json').read_text())['root_artifact'];archive=ABI/artifact['root_archive']
        if digest(archive)!=artifact['archive_sha256']:raise ValueError('installer archive changed')
        command='mkdir /rdroot && tar -xpf /work/'+artifact['root_archive']+' -C /rdroot && cp /work/out/terminal/session-probe /rdroot/usr/bin/rdxnu-tty-session && cp /work/out/terminal/session-jobs /rdroot/usr/bin/rdxnu-tty-jobs && chroot /rdroot /usr/bin/rdxnu-tty-session && chroot /rdroot /usr/bin/rdxnu-tty-jobs'
        log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work:ro',BASE,'sh','-c',command])
        if log.count('ARCH_TTY_JOB_CONTROL_CORE_PASS')!=1 or log.count('ARCH_PTY_SHELL_CORE_PASS')!=1 or 'ARCH_TTY_SHELL_STATUS=9472' not in log:raise ValueError('missing Arch PTY reference result: '+log)
        (OUT/'arch-pty-reference.log').write_text(log);report.update(linux_reference_pass=True,linux_image=BASE,root_archive_sha256=artifact['archive_sha256'],linux_reference_log_sha256=hashlib.sha256(log.encode()).hexdigest())
    (OUT/'session-verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
