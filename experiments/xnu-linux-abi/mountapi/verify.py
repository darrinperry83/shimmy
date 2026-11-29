#!/usr/bin/env python3
"""Compare detached mount lifetime and credential publication against real Linux."""
import hashlib,json,subprocess
from pathlib import Path
HERE=Path(__file__).resolve().parent
ABI=HERE.parent
OUT=ABI/'out/mountapi'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(args):
 r=subprocess.run(args,capture_output=True,text=True,timeout=45)
 if r.returncode:raise RuntimeError(r.stdout+r.stderr)
 return r.stdout
def main():
 OUT.mkdir(parents=True,exist_ok=True)
 base=['docker','run','--rm','--network','none','-v',str(ABI)+':/work',IMAGE]
 run(base+['sh','-c','cc -O2 -Wall -Wextra -Werror /work/mountapi/probe.c -o /work/out/mountapi/dynamic'])
 artifact=json.loads((ABI/'installer/evidence.json').read_text())['root_artifact'];archive=ABI/artifact['root_archive']
 if digest(archive)!=artifact['archive_sha256']:raise ValueError('root archive changed')
 command='mkdir /rdroot && tar -xpf /work/'+artifact['root_archive']+' -C /rdroot && cp /work/out/mountapi/dynamic /rdroot/usr/bin/mountapi-probe && mount --bind /rdroot /rdroot && mount --bind /dev /rdroot/dev && chroot /rdroot /usr/bin/mountapi-probe'
 root=run(base[:3]+['--privileged']+base[3:]+['sh','-c',command])
 if any(root.count(marker+'\n')!=1 for marker in ('LINUX_MOUNTAPI_PASS','LINUX_ROOT_DEVICE_IDENTITY_PASS','LINUX_BIND_SUBTREE_PASS','LINUX_PRIVATE_MOUNT_VIEW_PASS','LINUX_MOUNT_MOVE_ROOT_PASS','LINUX_BIND_FILE_MMAP_PASS','LINUX_MOUNT_SHARED_PEERS_PASS')):raise ValueError('missing reference markers')
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',str(HERE/'run.c'),'-o',str(OUT/'run')])
 (OUT/'linux-reference.log').write_text(root)
 report=dict(linux_reference_pass=True,linux_reference_kernel=run(base+['uname','-r']).strip(),linux_image=IMAGE,linux_elf_sha256=digest(OUT/'dynamic'),native_supervisor_sha256=digest(OUT/'run'),probe_source_sha256=digest(HERE/'probe.c'),supervisor_source_sha256=digest(HERE/'run.c'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_runtime_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
if __name__=='__main__':main()
