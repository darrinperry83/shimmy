#!/usr/bin/env python3
"""Recompose source overlays without mutation and compare the completed build."""
import argparse
import hashlib
import json
from pathlib import Path
from types import SimpleNamespace
from build_vm_baseline import personality_edits, elf_svc_source
import prepare

HERE=Path(__file__).resolve().parent
ROOT=HERE/'out/xnu'
def audit(candidate):
    build=json.loads((candidate/'build-result.json').read_text())
    collection=json.loads((candidate/'collection-result.json').read_text())
    if build.get('returncode')!=0 or not build['source_restored']:
        raise ValueError('build must succeed and restore its source checkout')
    # sleh is built separately from the feature overlay map; qualify it too.
    import subprocess
    original=subprocess.check_output(['git','-C',str(ROOT),'show',f'HEAD:{prepare.SLEH}'])
    svc=prepare.patched(original).encode() if build['svc_probe_present'] else original
    if build['elf_experiment']:svc=elf_svc_source(svc)
    if hashlib.sha256(svc).hexdigest()!=build['svc_source_sha256']:
        raise ValueError('SVC dispatch source differs from compiled entry')
    args=SimpleNamespace(with_elf=build['elf_experiment'],with_arch_loader=build['arch_loader_experiment'],
        startup_entry_mode=build['startup_entry_mode'])
    for feature in ('console','terminal','core','memory','files','startup','paths','process','interp','events','reactor','launch','subreaper','domain','pid','mounts'):
        setattr(args,'with_linux_'+feature,build.get('linux_'+feature+'_experiment',False))
    edits=personality_edits(ROOT,args)
    sources={str(path.relative_to(ROOT)):hashlib.sha256(after).hexdigest() for path,(_,after) in edits.items()}
    if sources!=build['elf_source_sha256']:
        changed=sorted(key for key in sources.keys()|build['elf_source_sha256'].keys() if sources.get(key)!=build['elf_source_sha256'].get(key))
        raise ValueError('source differs from compiled overlay: '+', '.join(changed))
    restored=all((not path.exists()) if before is None else path.read_bytes()==before for path,(before,_) in edits.items())
    if not restored:raise ValueError('source checkout differs from restored baseline')
    report=dict(kernel_uuid=collection['kernel_uuid'],source_restored=True,all_compiled_overlays_match=True,
        svc_source_sha256=build['svc_source_sha256'],svc_source_matches=True,
        overlay_count=len(sources),startup_assembly_offsets=build['startup_assembly_offsets'],sources=sources)
    return report
def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('candidate',type=Path);parser.add_argument('--output',type=Path);args=parser.parse_args()
    report=audit(args.candidate.resolve());text=json.dumps(report,indent=2)+'\n'
    if args.output:args.output.write_text(text)
    print(text,end='')
if __name__=='__main__':main()
