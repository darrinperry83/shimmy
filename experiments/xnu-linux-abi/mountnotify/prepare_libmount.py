#!/usr/bin/env python3
"""Freeze the original libmount path, rather than infer it from raw epoll tests."""
import hashlib,json,shutil,subprocess
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
OUT=ABI/'out/libmount'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def run(args):
    r=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=60)
    if r.returncode:raise RuntimeError(r.stdout+r.stderr)
    return r.stdout+r.stderr
def main():
    OUT.mkdir(exist_ok=True)
    root=OUT/'rootfs'
    # Only the derived dependency copy is replaced, never an installer root.
    if root.exists():shutil.rmtree(root)
    script=r'''set -eu
cc -O2 -Wall -Wextra -Werror /work/mountnotify/libmount_probe.c -lmount -o /work/out/libmount/probe
mkdir -p /work/out/libmount/rootfs/usr/bin /work/out/libmount/rootfs/proc /work/out/libmount/rootfs/run /work/out/libmount/rootfs/tmp
cp /work/out/libmount/probe /work/out/libmount/rootfs/usr/bin/libmount-probe
cc -O2 -Wall -Wextra -Werror /work/service_boot/filesystem_probe.c -o /work/out/libmount/rootfs/usr/bin/filesystem-probe
for library in $(ldd /work/out/libmount/probe | awk '/=> \// {print $3} /^[[:space:]]*\/lib/ {print $1}'); do
 cp -L --parents "$library" /work/out/libmount/rootfs
done
pkg-config --modversion mount
uname -r
for mode in kernel nested system; do
 unshare --mount --propagation private chroot /work/out/libmount/rootfs /usr/bin/libmount-probe "$mode"
done
unshare --mount --propagation private chroot /work/out/libmount/rootfs /usr/bin/filesystem-probe
'''
    log=run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work',IMAGE,'sh','-c',script])
    for mode in ['kernel','nested','system']:
        if log.count('LINUX_ORIGINAL_LIBMOUNT_MONITOR_PASS mode='+mode+'\n')!=1:raise ValueError(log)
    (OUT/'linux-reference.log').write_text(log)
    run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',ABI/'mountnotify/libmount_run.c','-o',OUT/'run'])
    run(['/usr/bin/tar','-cf',OUT/'root.tar','-C',root,'.'])
    report=dict(linux_reference_pass=True,linux_image=IMAGE,
        linux_elf_sha256=digest(OUT/'probe'),native_supervisor_sha256=digest(OUT/'run'),
        probe_source_sha256=digest(ABI/'mountnotify/libmount_probe.c'),
        supervisor_source_sha256=digest(ABI/'mountnotify/libmount_run.c'),
        reference_log_sha256=digest(OUT/'linux-reference.log'),root_archive_sha256=digest(OUT/'root.tar'),
        files={str(p.relative_to(root)):digest(p) for p in sorted(root.rglob('*')) if p.is_file()},
        native_libmount_monitor_pass=False,original_tmp_mount_unit_pass=False,full_init_boot_pass=False)
    (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2));print(log)
if __name__=='__main__':main()
