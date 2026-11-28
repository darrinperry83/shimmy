#!/usr/bin/env python3
"""Prepare the known service-boot contracts on pinned Linux before kernel ports."""
import hashlib,json,subprocess
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
OUT=ABI/'out/service-boot'
IMAGE='sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 OUT.mkdir(exist_ok=True)
 results={}
 markers={'ipc':['LINUX_SERVICE_BOOT_IPC_REFERENCE_PASS'],'mount':['LINUX_CHILD_MOUNT_VISIBILITY_NOTIFY_PASS'],'policy':['LINUX_CAPABILITY_DROP_NATIVE_AUTHORITY_CONTRACT_PASS','LINUX_BROKER_CREDENTIAL_TRANSITION_CONTRACT_PASS','LINUX_OOM_POLICY_VALUES_PERMISSIONS_REFERENCE_PASS'],'filesystem':['LINUX_DIRECTORY_CREATE_RENAME_REMOVE_WATCH_PASS'],'bus_event':['LINUX_ORIGINAL_LIBSYSTEMD_PEER_BUS_EVENT_REPLY_PASS']}
 for name in ['ipc','mount','policy','filesystem','bus_event']:
  binary=f'/work/out/service-boot/{name}-probe'
  launch=f'unshare --mount --propagation private {binary} --domain-root' if name=='mount' else binary
  flags=' -lsystemd' if name=='bus_event' else ''
  command=f'cc -O2 -Wall -Wextra -Werror /work/service_boot/{name}_probe.c -o {binary}{flags} && {launch}'
  r=subprocess.run(['docker','run','--rm','--privileged','--network','none','-v',f'{ABI}:/work',IMAGE,'sh','-c',command],capture_output=True,text=True,timeout=30)
  log=OUT/(name+'-linux.log');log.write_text(r.stdout+r.stderr)
  passed=r.returncode==0 and all(r.stdout.count(marker+'\n')==1 for marker in markers[name])
  results[name]=dict(status=r.returncode,source_sha256=digest(ABI/'service_boot'/(name+'_probe.c')),linux_elf_sha256=digest(OUT/(name+'-probe')) if (OUT/(name+'-probe')).exists() else None,log_sha256=digest(log),linux_reference_pass=passed,native_runtime_pass=False)
  print(name,r.returncode,r.stdout+r.stderr,flush=True)
 kernel=subprocess.check_output(['docker','run','--rm','--network','none',IMAGE,'uname','-r'],text=True,timeout=20).strip()
 catalog=ABI/'service_boot/unit-catalog.json'
 report=dict(linux_image=IMAGE,linux_reference_kernel=kernel,unit_catalog_sha256=digest(catalog) if catalog.exists() else None,contracts=results,native_service_boot_pass=False,native_oom_pressure_policy_pass=False,full_init_boot_pass=False)
 (OUT/'prepared-reference.json').write_text(json.dumps(report,indent=2)+'\n')
 if any(not r['linux_reference_pass'] for r in results.values()):raise SystemExit(1)
if __name__=='__main__':main()
