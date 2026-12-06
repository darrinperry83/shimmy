#!/usr/bin/env python3
"""Recompose source overlays without mutation and compare the completed build."""
import argparse
import fcntl
import hashlib
import json
import re
import uuid
from pathlib import Path
from types import SimpleNamespace
from build_vm_baseline import KERNEL_BUILD_LOCK, personality_edits, elf_svc_source
import prepare

HERE=Path(__file__).resolve().parent
ROOT=HERE/'out/xnu'

def overlay_profile(build):
    args=SimpleNamespace(with_elf=build['elf_experiment'],with_arch_loader=build['arch_loader_experiment'],
        startup_entry_mode=build['startup_entry_mode'],
        with_physical_boot=build.get('physical_boot_experiment',False))
    for feature in ('console','terminal','core','memory','files','startup','paths','process','interp','events','reactor','launch','subreaper','domain','pid','mounts'):
        setattr(args,'with_linux_'+feature,build.get('linux_'+feature+'_experiment',False))
    return args

def verify_build_collection(build,collection):
    # A successful rebuild can leave the previous collection-result.json in
    # place until linking completes. Matching source hashes alone cannot bind
    # that older collection to the newly compiled kernel.
    matches=re.findall(r'\bUUID:\s+([0-9a-fA-F-]{36})\b',str(build.get('uuid_output','')))
    if len(matches)!=1:raise ValueError('compiled kernel UUID missing or ambiguous')
    try:compiled=str(uuid.UUID(matches[0])).upper();linked=str(uuid.UUID(collection.get('kernel_uuid',''))).upper()
    except (ValueError,AttributeError,TypeError) as error:raise ValueError('invalid compiled/linked kernel UUID') from error
    compiled_hash=build.get('kernel_sha256','');linked_hash=collection.get('kernel_sha256','')
    if not isinstance(compiled_hash,str) or not isinstance(linked_hash,str) or not re.fullmatch(r'[0-9a-fA-F]{64}',compiled_hash) or not re.fullmatch(r'[0-9a-fA-F]{64}',linked_hash):raise ValueError('compiled/linked kernel digest missing or invalid')
    if compiled!=linked or compiled_hash.lower()!=linked_hash.lower():raise ValueError('linked collection does not match compiled kernel identity')
    return compiled,compiled_hash.lower()

def audit(candidate):
    # The builder temporarily overlays the same source tree this audit reads.
    with KERNEL_BUILD_LOCK.open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_SH)
        return _audit_locked(candidate)

def _audit_locked(candidate):
    build=json.loads((candidate/'build-result.json').read_text())
    collection=json.loads((candidate/'collection-result.json').read_text())
    if build.get('returncode')!=0 or not build['source_restored']:
        raise ValueError('build must succeed and restore its source checkout')
    compiled_uuid,compiled_hash=verify_build_collection(build,collection)
    # sleh is built separately from the feature overlay map; qualify it too.
    import subprocess
    original=subprocess.check_output(['git','-C',str(ROOT),'show',f'HEAD:{prepare.SLEH}'])
    svc=prepare.patched(original).encode() if build['svc_probe_present'] else original
    if build['elf_experiment']:svc=elf_svc_source(svc)
    if hashlib.sha256(svc).hexdigest()!=build['svc_source_sha256']:
        raise ValueError('SVC dispatch source differs from compiled entry')
    edits=personality_edits(ROOT,overlay_profile(build))
    sources={str(path.relative_to(ROOT)):hashlib.sha256(after).hexdigest() for path,(_,after) in edits.items()}
    if sources!=build['elf_source_sha256']:
        changed=sorted(key for key in sources.keys()|build['elf_source_sha256'].keys() if sources.get(key)!=build['elf_source_sha256'].get(key))
        raise ValueError('source differs from compiled overlay: '+', '.join(changed))
    restored=all((not path.exists()) if before is None else path.read_bytes()==before for path,(before,_) in edits.items())
    if not restored:raise ValueError('source checkout differs from restored baseline')
    report=dict(kernel_uuid=collection['kernel_uuid'],build_collection_identity_matches=True,compiled_kernel_uuid=compiled_uuid,compiled_kernel_sha256=compiled_hash,source_restored=True,all_compiled_overlays_match=True,
        svc_source_sha256=build['svc_source_sha256'],svc_source_matches=True,
        overlay_count=len(sources),startup_assembly_offsets=build['startup_assembly_offsets'],sources=sources)
    return report
def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('candidate',type=Path);parser.add_argument('--output',type=Path);args=parser.parse_args()
    report=audit(args.candidate.resolve());text=json.dumps(report,indent=2)+'\n'
    if args.output:args.output.write_text(text)
    print(text,end='')
if __name__=='__main__':main()
