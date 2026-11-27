#!/usr/bin/env python3
"""Resolve a saved VM panic against its exact linked Mach-O kernel collection.

Use collection symbol addresses, not the unlinked kernel's TEXT_EXEC layout.
This command reads local artifacts only and never changes a VM or boot policy.
"""
import argparse,bisect,hashlib,json,re,struct
from pathlib import Path
from stock_collection import load_commands,image_uuid

def symbolize(collection,panic_file):
    data=collection.read_bytes();text=panic_file.read_text()
    try:report=json.loads(text)
    except json.JSONDecodeError:report=json.loads(text.split('\n',1)[1])
    panic=report['panicString']
    uuid=re.search(r'Kernel UUID: ([A-Fa-f0-9-]+)',panic).group(1).upper()
    slide=int(re.search(r'KernelCache slide:\s*(0x[0-9a-fA-F]+)',panic).group(1),16)
    images=[]
    for cmd,p,size in load_commands(data):
        if cmd!=0x80000035:continue
        name_offset=struct.unpack_from('<I',data,p+24)[0]
        if not 32<=name_offset<size:raise ValueError('invalid fileset identifier')
        name=data[p+name_offset:p+size].split(b'\0',1)[0].decode()
        header=struct.unpack_from('<Q',data,p+16)[0]
        image=dict(identifier=name,uuid=image_uuid(data,header),ranges=[],symbols=[])
        symtab=None
        for kind,q,z in load_commands(data,header):
            if kind==0x19:
                va,length=struct.unpack_from('<QQ',data,q+24)
                prot=struct.unpack_from('<i',data,q+60)[0]
                if prot&4:image['ranges'].append((va,va+length))
            elif kind==2:symtab=struct.unpack_from('<IIII',data,q+8)
        if symtab:
            off,count,strings,length=symtab
            if off+count*16>len(data) or strings+length>len(data):raise ValueError('truncated symbol table')
            for i in range(count):
                st,kind,section,desc,va=struct.unpack_from('<IBBHQ',data,off+16*i)
                if kind&0xe0 or kind&0x0e!=0x0e or st>=length:continue
                if not any(lo<=va<hi for lo,hi in image['ranges']):continue
                start=strings+st;end=data.find(b'\0',start,strings+length)
                if end<0:raise ValueError('unterminated symbol')
                image['symbols'].append((va,data[start:end].decode(errors='replace')))
        image['symbols'].sort();image['keys']=[v for v,_ in image['symbols']];images.append(image)
    kernels=[i for i in images if i['identifier']=='com.apple.kernel']
    if len(kernels)!=1 or kernels[0]['uuid']!=uuid:raise ValueError('panic kernel UUID does not match collection')
    addresses=sorted(set(int(x,16) for x in re.findall(r'\b(?:pc|lr):?\s+(0x[0-9a-fA-F]+)',panic)))
    resolved=[]
    for address in addresses:
        unslid=address-slide
        for image in images:
            if not any(lo<=unslid<hi for lo,hi in image['ranges']):continue
            index=bisect.bisect_right(image['keys'],unslid)-1
            if index<0:continue
            start,name=image['symbols'][index]
            resolved.append(dict(address=hex(address),unslid_address=hex(unslid),image=image['identifier'],image_uuid=image['uuid'],symbol=name,offset=hex(unslid-start)))
            break
    return dict(kernel_uuid=uuid,collection_sha256=hashlib.sha256(data).hexdigest(),panic_sha256=hashlib.sha256(panic_file.read_bytes()).hexdigest(),kernelcache_slide=hex(slide),resolved=resolved)

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('collection',type=Path);parser.add_argument('panic',type=Path);parser.add_argument('--output',type=Path);args=parser.parse_args()
    text=json.dumps(symbolize(args.collection,args.panic),indent=2)+'\n'
    if args.output:args.output.write_text(text)
    print(text,end='')
if __name__=='__main__':main()
