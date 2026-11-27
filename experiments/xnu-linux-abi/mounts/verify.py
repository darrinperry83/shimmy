#!/usr/bin/env python3
"""Build and compare the same mount/VM fixture on real Linux and native XNU."""
import argparse,hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/mounts'
BASE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def run(argv):
    r=subprocess.run(list(map(str,argv)),text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=90)
    if r.returncode:raise RuntimeError(r.stdout)
    return r.stdout
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--linux-reference',action='store_true');args=p.parse_args();OUT.mkdir(exist_ok=True)
    run(['xcrun','clang','--target=aarch64-linux-gnu','-ffreestanding','-fno-builtin','-fno-stack-protector','-ffixed-x18','-O2','-Wall','-Wextra','-Werror','-c',HERE/'probe.c','-o',OUT/'mounts-probe.o'])
    run(['ld.lld','-m','aarch64elf','-z','max-page-size=16384','--build-id=none','-static','-e','_start',OUT/'mounts-probe.o','-o',OUT/'mounts-probe'])
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',HERE/'run.c','-o',OUT/'mounts-run'])
    report=dict(linux_elf_sha256=hashlib.sha256((OUT/'mounts-probe').read_bytes()).hexdigest(),native_supervisor_sha256=hashlib.sha256((OUT/'mounts-run').read_bytes()).hexdigest(),xnu_tmpfs_runtime_pass=False,complete_mount_api_pass=False,full_init_boot_pass=False)
    if args.linux_reference:
        output=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work:ro',BASE,'sh','-c','cc -O2 -Wall -Wextra -Werror /work/mounts/run.c -o /tmp/mounts-run && /tmp/mounts-run /work/out/mounts/mounts-probe'])
        for marker in ('LINUX_TMPFS_MOUNT_PASS','LINUX_MOUNT_PATH_BATCH_PASS','LINUX_PROC_VFS_CORE_PASS','LINUX_MOUNT_RUNTIME_BATCH_PASS','LINUX_DEVICE_MOUNT_CORE_PASS','LINUX_DEVPTS_TTY_CORE_PASS','NATIVE_MOUNTS_CONTROL_PASS'):
            if output.count(marker)!=1:raise RuntimeError(f'missing/duplicate reference gate: {marker}\n{output}')
        report.update(linux_image=BASE,linux_reference=output)
    (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
