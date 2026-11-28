#!/usr/bin/env python3
"""Freeze real-library peer-bus and zero-interest contracts before native edits."""
import hashlib,json,shutil,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
OUT=ABI/'out/service-events'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def run(args,timeout=40):
 r=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=timeout)
 if r.returncode:raise RuntimeError(r.stdout+r.stderr)
 return r.stdout+r.stderr
def main():
 OUT.mkdir(exist_ok=True)
 run([sys.executable,ABI/'sockets/verify_streams.py','--event-state'])
 prepared=json.loads((ABI/'out/service-boot/prepared-reference.json').read_text())
 fixture=prepared['contracts']['bus_event'];source=ABI/'service_boot/bus_event_probe.c';binary=ABI/'out/service-boot/bus_event-probe'
 if not fixture['linux_reference_pass'] or fixture['source_sha256']!=digest(source) or fixture['linux_elf_sha256']!=digest(binary):raise ValueError('prepare.py bus_event reference changed')
 dependency=ABI/'out/reactor/rootfs';baseline=json.loads((ABI/'out/reactor/verification.json').read_text())
 for name,sha in baseline['files'].items():
  if digest(dependency/name)!=sha:raise ValueError('original Arch dependency changed: '+name)
 root=OUT/'rootfs';shutil.copytree(dependency,root,dirs_exist_ok=True)
 shutil.copy2(binary,root/'usr/bin/bus-event-probe')
 run(['xcrun','clang','-O2','-Wall','-Wextra','-Werror',ABI/'service_boot/bus_event_run.c','-o',OUT/'bus-event-run'])
 log=run(['docker','run','--rm','--network','none','-v',f'{OUT}:/events:ro',IMAGE,'sh','-c','pkg-config --modversion libsystemd && sha256sum /usr/lib/libsystemd.so.0 && chroot /events/rootfs /usr/bin/bus-event-probe'])
 if log.count('LINUX_ORIGINAL_LIBSYSTEMD_PEER_BUS_EVENT_REPLY_PASS\n')!=1:raise ValueError(log)
 (OUT/'linux-reference.log').write_text(log)
 report=dict(linux_reference_pass=True,linux_image=IMAGE,linux_reference_kernel=prepared['linux_reference_kernel'],zero_interest_reference=json.loads((ABI/'out/sockets-event-state/verification.json').read_text()),bus_fixture=fixture,files={str(p.relative_to(root)):digest(p) for p in sorted(root.rglob('*')) if p.is_file() and not p.is_symlink()},native_supervisor_source_sha256=digest(ABI/'service_boot/bus_event_run.c'),native_supervisor_sha256=digest(OUT/'bus-event-run'),reference_log_sha256=digest(OUT/'linux-reference.log'),native_bus_event_reply_pass=False,systemd_private_bus_pass=False,full_init_boot_pass=False)
 (OUT/'verification.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2));print(log)
if __name__=='__main__':main()
