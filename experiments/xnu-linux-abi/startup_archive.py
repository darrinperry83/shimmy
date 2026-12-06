"""Redirect pinned 25F80 KDK locore imports without changing code bytes.

The target matrix qualifies an offline linker transformation only. It does not
establish that another Mac's driver collection links or boots.
"""
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess

# Exact SHA-256 pins for Apple KDK_26.5.1_25F80 DEVELOPMENT archives/locore.
SUPPORT = {
    'VMAPPLE': ('15880a9a5433d161afe1e6c3fec7ae48053fb1d57ac53f60849d6d0da4fdbbcb',
                '8a2c05e147337b2aaa37ad2057fafd5991314abada02400bf10266e4faa7f7ea'),
    'T6000': ('50e0a95d96d08d011c83022130bf5160de92e223507c1f774b386413744342de',
              'b692c633c0f56ae90039897eeb9dc218b216c447bab01cb865d78331c4beb43a'),
    'T6020': ('7e0b96e23b7600ec33b839235abed00ec1243c1aa4c7e1e6b72997c0733adec3',
              '7a4547c09fa39c56fedfa00ab164095d8fc5c21ab49d90edd8c9362474387549'),
    'T6030': ('964b6ef419bea46e751a60ea517aff8313017ac9b973c22101969730c618058d',
              '0c1d2287342625c203e0b0e9a2b690ff0f2b727671a1f97ba81fbf34f3b8a476'),
    'T6031': ('577338ce257238c4949317c561c63f44fc3938b1133e6054fe880f5e1f81b6df',
              '0c1d2287342625c203e0b0e9a2b690ff0f2b727671a1f97ba81fbf34f3b8a476'),
    'T6041': ('0d6e1e153a0b1753527c39b7f7fd889b23a2416bcfb76650feaa75ef11f56a33',
              'a219d155fa211925348606170e83bebd8dcc5e82d2d38a7857d4a2c833c156ac'),
    'T6050': ('8fe662c1b42b248cd0c5ca08434abfea5f9161cb862a61fb5e8bbdbd3a2cd034',
              '9569b7dc89d99494588ad62e7ae80752a50b30c2dc86499199c381f37985ece0'),
    'T8103': ('1322e1cb7f872f169ebf62ad86e28b008853fab6e8cf29e9e52e59765f33ad71',
              'f335b5ff42c586f89fd14b936b1a85eb5ec1da6ec4e436db4933335ba3e4249f'),
    'T8112': ('e68ddecba22b000553001e2b7a6d0e1a8602b680337c1e2701e397b2587b1ccf',
              '7a4547c09fa39c56fedfa00ab164095d8fc5c21ab49d90edd8c9362474387549'),
    'T8122': ('c27ea9aa6868d473551246e9ca600f257433172ba34b9e2781385a5e4fc129f8',
              '0c1d2287342625c203e0b0e9a2b690ff0f2b727671a1f97ba81fbf34f3b8a476'),
    'T8132': ('694994d9346d2748c08383c638ca14d27aa90c7ec40738671d4e002ffa96250d',
              'a219d155fa211925348606170e83bebd8dcc5e82d2d38a7857d4a2c833c156ac'),
    'T8142': ('67a708137b58eea0392a162b6e9122a1a0d96fc0ae8f5b4f3a50e4d2fe6d9602',
              '9569b7dc89d99494588ad62e7ae80752a50b30c2dc86499199c381f37985ece0'),
}
IMPORTS={b'_ml_sign_thread_state':b'_rd_linux_entry_sign',
         b'_ml_check_signed_state':b'_rd_linux_entry_check'}

def redirect(data, locore_sha):
    """Change nlist string indexes only, never symbol/relocation indexes."""
    if hashlib.sha256(data).hexdigest()!=locore_sha:
        raise ValueError('unqualified KDK locore object')
    out=bytearray(data)
    magic,cpu,_,kind,count,size,_,_=struct.unpack_from('<8I',out)
    if (magic,cpu,kind)!=(0xfeedfacf,0x100000c,1):raise ValueError('expected ARM64 Mach-O object')
    offset=32;symtab=None
    for _ in range(count):
        command,length=struct.unpack_from('<II',out,offset)
        if length<8 or offset+length>32+size:raise ValueError('invalid commands')
        if command==2:
            if symtab is not None or length!=24:raise ValueError('unexpected symbol table')
            symtab=offset
        offset+=length
    if offset!=32+size or symtab is None:raise ValueError('missing symbols')
    _,_,symbols,number,strings,string_size=struct.unpack_from('<6I',out,symtab)
    if symbols+number*16>strings or strings+string_size!=len(out):raise ValueError('unbounded symbol table')
    original=bytes(out[strings:]);new_strings=bytearray(original);seen=set();allowed=set(range(symtab+20,symtab+24))
    for i in range(number):
        entry=symbols+i*16
        index,type_,section,desc,value=struct.unpack_from('<IBBHQ',out,entry)
        if index>=len(original):raise ValueError('invalid symbol name')
        end=original.find(b'\0',index)
        if end<0:raise ValueError('unterminated symbol')
        name=original[index:end]
        if name not in IMPORTS:continue
        if type_!=1 or section or value or name in seen:raise ValueError('expected one undefined external per helper')
        seen.add(name)
        struct.pack_into('<I',out,entry,len(new_strings))
        allowed.update(range(entry,entry+4))
        new_strings.extend(IMPORTS[name]+b'\0')
    if seen!=IMPORTS.keys():raise ValueError('missing locore helper import')
    new_strings.extend(b'\0' * (-(strings + len(new_strings)) % 8))
    struct.pack_into('<I',out,symtab+20,len(new_strings))
    out[strings:]=new_strings
    if any(a!=b and i not in allowed for i,(a,b) in enumerate(zip(data,out))):
        raise ValueError('changed bytes outside symbol-name metadata')
    return bytes(out)

def bridge_archive(target, kdk, machine='VMAPPLE'):
    if machine not in SUPPORT:
        raise ValueError(f'no pinned KDK entry bridge for {machine}')
    archive_sha, locore_sha = SUPPORT[machine]
    source=kdk/f'System/Library/KernelSupport/lib{machine}.os.DEVELOPMENT.a'
    if hashlib.sha256(source.read_bytes()).hexdigest()!=archive_sha:
        raise ValueError('unqualified KDK support archive')
    members=subprocess.check_output(['xcrun','ar','-t',str(source)],text=True).splitlines()
    members=[n for n in members if not n.startswith('__.SYMDEF')]
    if members.count('locore.o')!=1:raise ValueError('expected one locore')
    original=subprocess.check_output(['xcrun','ar','-p',str(source),'locore.o'])
    modified=redirect(original, locore_sha)
    folder=target/'kdk-bridge';folder.mkdir(exist_ok=True)
    (folder/'locore.o').write_bytes(modified)
    destination=target/f'lib{machine}.linux-entry.a';shutil.copy2(source,destination)
    subprocess.run(['xcrun','ar','-r',str(destination),str(folder/'locore.o')],check=True)
    actual=subprocess.check_output(['xcrun','ar','-t',str(destination)],text=True).splitlines()
    if [n for n in actual if not n.startswith('__.SYMDEF')]!=members:raise ValueError('changed archive membership')
    for name in members:
        expected=modified if name=='locore.o' else subprocess.check_output(['xcrun','ar','-p',str(source),name])
        if subprocess.check_output(['xcrun','ar','-p',str(destination),name])!=expected:
            raise ValueError(f'unexpected member change: {name}')
    return destination,dict(original_sha256=archive_sha,modified_sha256=hashlib.sha256(destination.read_bytes()).hexdigest(),
        locore_original_sha256=locore_sha,locore_modified_sha256=hashlib.sha256(modified).hexdigest(),
        redirected_imports={a.decode():b.decode() for a,b in IMPORTS.items()},
        instruction_and_relocation_bytes_unchanged=True,other_members_byte_identical=True)


def verify_linked(kernel, machine='VMAPPLE'):
    """Check resolved call sites in the final kernel, rather than just archive intent."""
    if machine not in SUPPORT:
        raise ValueError(f'no pinned KDK entry bridge for {machine}')
    symbols=subprocess.check_output(['xcrun','nm','-n',str(kernel)],text=True)
    bases=[int(line.split()[0],16) for line in symbols.splitlines() if line.endswith(' _ExceptionVectorsBase')]
    if len(bases)!=1:raise ValueError('missing/duplicate exception vector base')
    evidence={}
    exact_calls = {
        'VMAPPLE': ((0x1de8, '_rd_linux_entry_sign'), (0x22f8, '_rd_linux_entry_check')),
        'T6020': ((0x1850, '_rd_linux_entry_sign'), (0x1d98, '_rd_linux_entry_sign'),
                  (0x1e40, '_rd_linux_entry_check'), (0x229c, '_rd_linux_entry_check')),
    }
    if machine in exact_calls:
        # Preserve the original exact linked-call checks for the two already
        # qualified bridge variants.
        for offset,name in exact_calls[machine]:
            address=bases[0]+offset
            text=subprocess.check_output(['xcrun','llvm-objdump','-d','--no-show-raw-insn',
                f'--start-address={hex(address)}',f'--stop-address={hex(address+4)}',str(kernel)],text=True)
            if f'<{name}>' not in text or '\tbl\t' not in text:
                raise ValueError(f'KDK entry call did not resolve to {name}')
            evidence[hex(offset)]=name
    else:
        # These are the call offsets in the pinned Apple 25F80 DEVELOPMENT
        # kernel. The custom linker can shift subsequent sections, so verify
        # target, order, count and bounded position, not an assumed exact delta.
        stock_offsets = {
            'T6000': (0x1bec, 0x2148, 0x21f0, 0x2674),
            'T6030': (0x1928, 0x1e70, 0x1f18, 0x23a0),
            'T6031': (0x1928, 0x1e70, 0x1f18, 0x23a0),
            'T6041': (0x1e48, 0x2390, 0x2438, 0x28c0),
            'T6050': (0x1e48, 0x23d8, 0x2480, 0x2928),
            'T8103': (0x1a60, 0x201c),
            'T8112': (0x1928, 0x1e70, 0x1f18, 0x23a0),
            'T8122': (0x1928, 0x1e70, 0x1f18, 0x23a0),
            'T8132': (0x1e48, 0x2390, 0x2438, 0x28c0),
            'T8142': (0x1e48, 0x23d8, 0x2480, 0x2928),
        }
        if machine not in stock_offsets:
            raise ValueError(f'no pinned KDK vector call pattern for {machine}')
        offsets = stock_offsets[machine]
        names = (('_rd_linux_entry_sign', '_rd_linux_entry_check') if len(offsets) == 2 else
                 ('_rd_linux_entry_sign', '_rd_linux_entry_sign',
                  '_rd_linux_entry_check', '_rd_linux_entry_check'))
        text=subprocess.check_output(['xcrun','llvm-objdump','-d','--no-show-raw-insn',
            f'--start-address={hex(bases[0])}',f'--stop-address={hex(bases[0]+0x3000)}',
            str(kernel)],text=True)
        linked=[]
        for line in text.splitlines():
            match=re.match(r'^\s*([0-9a-fA-F]+):\s+bl\s+[^\n]*<(_rd_linux_entry_sign|_rd_linux_entry_check|_ml_sign_thread_state|_ml_check_signed_state)>', line)
            if match:
                linked.append((int(match.group(1),16)-bases[0], match.group(2)))
        if (tuple(name for _,name in linked) != names or
                any(offset % 4 or abs(offset-stock) > 0x400
                    for (offset,_),stock in zip(linked,offsets))):
            raise ValueError(f'KDK entry call pattern changed for {machine}: {linked}')
        evidence={hex(offset):name for offset,name in linked}
    wrappers=subprocess.check_output(['xcrun','llvm-objdump',
        '--disassemble-symbols=_rd_linux_entry_sign,_rd_linux_entry_check',
        '--no-show-raw-insn',str(kernel)],text=True)
    if '<_ml_sign_thread_state>' not in wrappers or '<_ml_check_signed_state>' not in wrappers:
        raise ValueError('original Apple helper delegation missing')
    return dict(entry_calls=evidence,original_apple_helpers_retained=True)
