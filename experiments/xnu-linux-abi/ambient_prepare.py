"""Linux capability ABI negotiation and queries over native identity."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 path=Path(root)/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
 s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'ambient/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
 s=replace_once(s,'    else if(nr==136)', '    else if(nr==90||nr==91)value=rd_linux_caps(p,state,nr==91);\n    else if(nr==167&&get_saved_state_reg(state,0)==47)value=rd_linux_empty_ambient(state);\n    else if(nr==167&&(get_saved_state_reg(state,0)==7||get_saved_state_reg(state,0)==8||get_saved_state_reg(state,0)==27||get_saved_state_reg(state,0)==28))value=rd_linux_default_securebits(p,state);\n    else if(nr==136)')
 edits[path]=(before,s.encode());return edits
