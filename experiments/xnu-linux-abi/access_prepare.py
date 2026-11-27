"""Linux faccessat/faccessat2 using native access authorization and held vnodes."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
    root=Path(root)
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
    s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'access/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
    s=replace_once(s,'    if (nr == 291) value=rd_linux_statx(p,state);', '    if (nr == 291) value=rd_linux_statx(p,state);\n    else if(nr==48||nr==439)value=rd_linux_access_dispatch(p,state,nr);')
    edits[path]=(before,s.encode())
    path=root/'bsd/vfs/vfs_syscalls.c';before,data=edits[path]
    s=data.decode()
    start=s.index('access1(vnode_t vp,');end=s.index('/*\n * access_extended:',start)
    part=s[start:end]
    part=replace_once(part,'\treturn error;\n}\n', (HERE/'access/authorize.inc').read_text())
    s=s[:start]+part+s[end:]
    edits[path]=(before,s.encode()+b'\n'+(HERE/'access/native.inc').read_bytes());return edits
