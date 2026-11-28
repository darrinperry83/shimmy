#!/usr/bin/env python3
"""Read the verified VM root's installed units; retain requirements and hashes."""
import hashlib,io,json,sys,tarfile
from pathlib import Path
ABI=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ABI/'installer'))
from vm_volume import rpc,volume_lock,verify,container,MANIFEST,TARGET
KEYS=set('Requires Requisite Wants BindsTo PartOf Before After Conflicts RequiresMountsFor ExecStart ExecStartPre ExecStartPost Type User Group DynamicUser SupplementaryGroups RuntimeDirectory RuntimeDirectoryMode RuntimeDirectoryPreserve StateDirectory CacheDirectory LogsDirectory ConfigurationDirectory PrivateTmp PrivateDevices PrivateUsers PrivateNetwork PrivateIPC ProtectSystem ProtectHome ProtectProc ProcSubset CapabilityBoundingSet AmbientCapabilities SecureBits NoNewPrivileges OOMScoreAdjust MemoryMin MemoryLow MemoryHigh MemoryMax TasksMax LimitNOFILE LimitMEMLOCK LimitNPROC RestrictAddressFamilies SystemCallFilter Sockets SocketUser SocketGroup SocketMode DirectoryMode PassCredentials PassSecurity PassPacketInfo Timestamping ListenStream ListenDatagram ListenSequentialPacket ListenFIFO ListenNetlink ListenMessageQueue ListenSpecial ListenUSBFunction NotifyAccess WatchdogSec ConditionCapability ConditionVirtualization ConditionPathExists ConditionPathIsReadWrite'.split())
def main():
 with volume_lock():
  volume=json.loads(MANIFEST.read_text());verify(volume,container())
  archive=rpc('/usr/bin/tar','-cf','-','-C',TARGET,'usr/lib/systemd/system','etc/systemd/system')
 root=json.loads((ABI/'out/installer/vm-root.json').read_text());records={};directives={}
 with tarfile.open(fileobj=io.BytesIO(archive)) as files:
  for member in files:
   if not (member.isfile() or member.issym()):continue
   if member.issym():records[member.name]=dict(kind='symlink',target=member.linkname);continue
   data=files.extractfile(member).read();fields={};section=''
   for line in data.decode(errors='replace').replace('\\\n','').splitlines():
    line=line.strip()
    if not line or line.startswith(('#',';')):continue
    if line.startswith('[') and line.endswith(']'):section=line[1:-1];continue
    if '=' not in line:continue
    key,value=line.split('=',1)
    fields.setdefault(section+'.'+key,[]).append(value)
    directives.setdefault(key,set()).add(value)
   records[member.name]=dict(kind='file',sha256=hashlib.sha256(data).hexdigest(),requirements=fields)
 report=dict(volume_uuid=volume['volume_uuid'],root_archive_sha256=root['archive_sha256'],unit_archive_sha256=hashlib.sha256(archive).hexdigest(),files=records,directive_values={k:sorted(v) for k,v in sorted(directives.items())},integration_directives=sorted(KEYS&directives.keys()),scope='Installed unit and drop-in catalogue, including every parsed directive and dependency symlink. Runtime generators and actual unit success require separate boot qualification.',native_full_init_boot_pass=False)
 output=ABI/'service_boot/unit-catalog.json';output.write_text(json.dumps(report,indent=2,sort_keys=True)+'\n')
 print('Captured',sum(v['kind']=='file' for v in records.values()),'unit/config files and',sum(v['kind']=='symlink' for v in records.values()),'links')
 print('Configured interface groups:',', '.join(sorted(directives)))
if __name__=='__main__':main()
