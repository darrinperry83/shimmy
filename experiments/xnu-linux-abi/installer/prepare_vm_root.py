#!/usr/bin/env python3
"""Deploy the pinned live installer root to the UUID-verified disposable VM volume."""
import hashlib,json,shutil
from pathlib import Path
from vm_volume import ABI,MANIFEST,TARGET,container,verify,rpc,volume_lock,ensure_root_idle
OUT=ABI/'out/installer'
RECORD=OUT/'vm-root.json'
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def sanitize_build_markers(volume):
    """Remove only known empty build sentinels, never follow an archive symlink."""
    ensure_root_idle();verify(volume,container());removed=[]
    for relative in ('.dockerenv','.dockerinit','run/.containerenv'):
        path=TARGET+'/'+relative
        metadata=rpc('/bin/sh','-c','if [ -e "$1" ] || [ -L "$1" ]; then /usr/bin/stat -f "%HT %z %u %g" "$1"; else echo absent; fi','sh',path).decode().strip()
        if metadata=='absent':continue
        if metadata!='Regular File 0 0 0':raise ValueError('unexpected build marker metadata; refusing removal: '+relative+' '+metadata)
        verify(volume,container());rpc('/bin/rm','--',path);removed.append(relative)
    return removed
def main():
    ensure_root_idle()
    volume=json.loads(MANIFEST.read_text());verify(volume,container())
    if not volume.get('case_probe_pass'):raise ValueError('case-sensitive volume probe required')
    artifact=json.loads((Path(__file__).parent/'evidence.json').read_text())['root_artifact']
    archive=ABI/artifact['root_archive'];expected=artifact['archive_sha256']
    if digest(archive)!=expected:raise ValueError('installer archive changed')
    if RECORD.exists():
        previous=json.loads(RECORD.read_text())
        if previous['volume_uuid']!=volume['volume_uuid'] or previous['archive_sha256']!=expected:raise ValueError('different root deployment already recorded')
        if previous['state']!='deployed':raise ValueError('incomplete deployment; inspect before retry')
    else:
        rpc('/bin/test','!','-e',TARGET+'/usr')
        shared=ABI/'out/vmapple/results'/('installer-'+expected[:16]+'.tar.gz')
        if not shared.exists():shutil.copy2(archive,shared)
        if digest(shared)!=expected:raise ValueError('shared archive changed')
        remote='/Volumes/My Shared Files/results/'+shared.name
        if rpc('/usr/bin/shasum','-a','256',remote).decode().split()[0]!=expected:raise ValueError('VM archive digest mismatch')
        # Persist intent before extraction. A failed run never becomes an
        # installed/bootable root and does not fall back to the Data directory.
        record=dict(volume_uuid=volume['volume_uuid'],container_uuid=volume['container_uuid'],mountpoint=TARGET,archive_sha256=expected,state='extracting',full_init_boot_pass=False,installer_pass=False)
        RECORD.write_text(json.dumps(record,indent=2)+'\n')
        verify(volume,container())
        rpc('/usr/bin/tar','--numeric-owner','-xpf',remote,'-C',TARGET)
        record['state']='deployed';RECORD.write_text(json.dumps(record,indent=2)+'\n')
    verify(volume,container())
    for path,metadata in artifact['required_files'].items():
        if rpc('/usr/bin/shasum','-a','256',TARGET+'/'+path).decode().split()[0]!=metadata['sha256']:raise ValueError('deployed file mismatch: '+path)
        actual=rpc('/usr/bin/stat','-f','%u %g %Lp',TARGET+'/'+path).decode().split()
        if actual!=[str(metadata['uid']),str(metadata['gid']),metadata['mode'].removeprefix('0o')]:raise ValueError('deployed owner/mode mismatch: '+path)
    entries=rpc('/bin/ls','-1',TARGET+'/var/lib/pacman/local').decode().splitlines()
    packages=[name for name in entries if name!='ALPM_DB_VERSION']
    if len(packages)!=artifact['package_count']:raise ValueError('package database count mismatch')
    removed=sanitize_build_markers(volume)
    record=json.loads(RECORD.read_text());record.update(required_files_verified=len(artifact['required_files']),package_database_count=len(packages),native_apfs_root_deployed=True,container_build_markers_absent=True,removed_container_build_markers=sorted(set(record.get('removed_container_build_markers',[])+removed)))
    RECORD.write_text(json.dumps(record,indent=2)+'\n');print(json.dumps(record,indent=2))
if __name__=='__main__':
    with volume_lock():main()
