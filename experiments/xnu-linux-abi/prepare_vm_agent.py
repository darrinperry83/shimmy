#!/usr/bin/env python3
"""Prepare an optional native command channel for the disposable Tart test VM."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tarfile
import urllib.request

ABI=Path(__file__).resolve().parent
OUT=ABI/'out/vm-agent'
URL='https://github.com/cirruslabs/tart-guest-agent/releases/download/v0.10.0/tart-guest-agent-darwin-all.tar.gz'
SHA='303a50d452753e36776ce8775e243be580bb3fc3ec8efde154320c37fd65b1a7'

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive',type=Path)
    args=parser.parse_args();OUT.mkdir(exist_ok=True)
    archive=args.archive or OUT/'tart-guest-agent-v0.10.0.tar.gz'
    if not archive.exists():
        if args.archive:raise FileNotFoundError(archive)
        with urllib.request.urlopen(URL,timeout=60) as response:
            data=response.read()
        if hashlib.sha256(data).hexdigest()!=SHA:raise ValueError('guest-agent archive digest mismatch')
        archive.write_bytes(data)
    if hashlib.sha256(archive.read_bytes()).hexdigest()!=SHA:
        raise ValueError('guest-agent archive digest mismatch')
    with tarfile.open(archive,'r:gz') as tar:
        members=[m for m in tar if m.isfile() and m.name.removeprefix('./')=='tart-guest-agent']
        if len(members)!=1:raise ValueError('unexpected agent archive layout')
        binary=tar.extractfile(members[0]).read()
    destination=OUT/'tart-guest-agent';destination.write_bytes(binary);destination.chmod(0o755)
    # The pinned universal release lacks a valid signature for both slices.
    # Ad-hoc sign only this local test copy so arm64 can execute it.
    subprocess.run(['codesign','--force','-s','-',destination],check=True)
    subprocess.run(['codesign','--verify','--strict',destination],check=True)
    result=dict(url=URL,version='0.10.0',archive_sha256=SHA,
                upstream_binary_sha256=hashlib.sha256(binary).hexdigest(),
                staged_binary_sha256=hashlib.sha256(destination.read_bytes()).hexdigest(),
                scope='Optional native Darwin test commands over Tart virtio sockets; not a Linux shell or production dependency')
    (OUT/'provenance.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))

if __name__=='__main__':main()
