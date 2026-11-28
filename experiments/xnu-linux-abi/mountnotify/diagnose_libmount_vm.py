#!/usr/bin/env python3
"""Retain exact original-libmount native failures without promoting raw tests."""
import hashlib,json,os,subprocess,sys
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,ensure_root_idle,TARGET
from start_vm_tty import deploy
sys.path.insert(0,str(ABI))
from audit_personality import audit
OUT=ABI/'out/libmount'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    fixture=json.loads((OUT/'verification.json').read_text())
    if not fixture['linux_reference_pass']:raise ValueError('Linux reference required')
    for path,key in [(OUT/'probe','linux_elf_sha256'),(OUT/'run','native_supervisor_sha256'),
        (OUT/'root.tar','root_archive_sha256'),(ABI/'mountnotify/libmount_probe.c','probe_source_sha256'),
        (ABI/'mountnotify/libmount_run.c','supervisor_source_sha256')]:
        if digest(path)!=fixture[key]:raise ValueError('artifact changed: '+str(path))
    for name,sha in fixture['files'].items():
        if digest(OUT/'rootfs'/name)!=sha:raise ValueError('dependency changed: '+name)
    report_path=OUT/'runtime-verification.json'
    report_path.unlink(missing_ok=True)
    with volume_lock():
        ensure_root_idle()
        uuid=rpc('/usr/sbin/sysctl','-n','kern.uuid').decode().strip()
        candidates=[p.parent for p in (ABI/'out/vmapple').glob('*mounts/collection-result.json') if json.loads(p.read_text())['kernel_uuid']==uuid]
        if len(candidates)!=1:raise ValueError('one matching candidate required')
        source=audit(candidates[0])
        # Run against identical library bytes, not a merely similar distro copy.
        expected=fixture['files']['usr/lib/libmount.so.1']
        if rpc('/usr/bin/shasum','-a','256',TARGET+'/usr/lib/libmount.so.1').decode().split()[0]!=expected:
            raise ValueError('fixture libmount differs from installed Arch')
        key=fixture['root_archive_sha256'][:16]
        remote='/Library/RDXNU-P0/libmount-fixture-'+key
        archive='/Library/RDXNU-P0/libmount-fixture-'+key+'.tar'
        deploy(OUT/'root.tar',archive)
        rpc('/bin/mkdir','-p',remote);rpc('/usr/bin/tar','-xpf',archive,'-C',remote)
        for name,sha in fixture['files'].items():
            if rpc('/usr/bin/shasum','-a','256',remote+'/'+name).decode().split()[0]!=sha:raise ValueError('deployed dependency mismatch')
        deploy(OUT/'run','/Library/RDXNU-P0/libmount-run');rpc('/bin/chmod','755','/Library/RDXNU-P0/libmount-run')
        env=os.environ.copy();env['TART_HOME']=str(ABI/'out/vm')
        cases={}
        keys=['rdxnu_linux_domains_live','rdxnu_memfd_live','rdxnu_socket_live','rdxnu_abstract_live',
            'rdxnu_linux_mm_live','rdxnu_linux_vfork_live','rdxnu_pidfd_live','rdxnu_fscontexts_live',
            'rdxnu_detached_mounts','rdxnu_mount_cleanup_pending','rdxnu_owned_mounts_live','rdxnu_mountinfo_live']
        for mode in ['kernel','nested','system','filesystem']:
            stdout=OUT/(mode+'-vm-stdout.log');stderr=OUT/(mode+'-vm-stderr.log')
            with stdout.open('wb') as output,stderr.open('wb') as errors:
                rc=subprocess.run([str(ABI/'out/vm-tools/tart.app/Contents/MacOS/tart'),'exec','rdxnu-25f80',
                    '/Library/RDXNU-P0/libmount-run',remote,mode],env=env,stdout=output,stderr=errors,timeout=30).returncode
            counts={key:int(rpc('/usr/sbin/sysctl','-n','kern.'+key)) for key in keys}
            passed=rc==0 and stdout.read_text().count(('LINUX_DIRECTORY_CREATE_RENAME_REMOVE_WATCH_PASS\n' if mode=='filesystem' else 'LINUX_ORIGINAL_LIBMOUNT_MONITOR_PASS mode='+mode+'\n'))==1
            cases[mode]=dict(status=rc,passed=passed,stdout_sha256=digest(stdout),stderr_sha256=digest(stderr),cleanup_counts=counts)
            report=dict(kernel_uuid=uuid,source_audit=source,fixture=fixture,cases=cases,
                native_libmount_monitor_pass=len(cases)==4 and all(c['passed'] for c in cases.values()),
                original_tmp_mount_unit_pass=False,full_init_boot_pass=False)
            report_path.write_text(json.dumps(report,indent=2)+'\n')
            if any(counts.values()) or rc not in (0,1):raise ValueError('native infrastructure/cleanup failure; retain report')
    print(json.dumps(report,indent=2))
    for mode in cases:
        print(mode);print((OUT/(mode+'-vm-stdout.log')).read_text());print((OUT/(mode+'-vm-stderr.log')).read_text())
    if not report['native_libmount_monitor_pass']:raise SystemExit(1)
if __name__=='__main__':main()
