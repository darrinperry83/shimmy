"""Linux capability ABI negotiation and queries over native identity."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 path=Path(root)/'bsd/sys/ucred.h';before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
 s=replace_once(data.decode(),'#define CRF_MAC_ENFORCE 0x00000002      /* force entry through MAC Framework */',
  '''#define CRF_MAC_ENFORCE 0x00000002      /* force entry through MAC Framework */
#define CRF_RDXNU_ID_RESTRICTED 0x00000100
#define CRF_RDXNU_KEEP_CAPS     0x00000200
/* Set-ID capability bits 6 and 7 are shifted by four (effective) or six (permitted). */
#define CRF_RDXNU_CAP_EFFECTIVE 0x00000c00
#define CRF_RDXNU_CAP_PERMITTED 0x00003000''')
 edits[path]=(before,s.encode())
 path=Path(root)/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
 s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'ambient/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
 s=replace_once(s,'    else if(nr==136)', '    else if(nr==90||nr==91)value=rd_linux_caps(p,state,nr==91);\n    else if(nr==167&&get_saved_state_reg(state,0)==47)value=rd_linux_empty_ambient(state);\n    else if(nr==167&&(get_saved_state_reg(state,0)==7||get_saved_state_reg(state,0)==8||get_saved_state_reg(state,0)==23||get_saved_state_reg(state,0)==27||get_saved_state_reg(state,0)==28))value=rd_linux_cap_prctl(p,state);\n    else if(nr==136)')
 s=replace_once(s,'    uint64_t nr = get_saved_state_reg(state, 8);',
  '''    uint64_t nr = get_saved_state_reg(state, 8);
    if (!rd_linux_cap_dispatch_allowed(nr,get_saved_state_reg(state,0))) {
        set_saved_state_reg(state,0,(uint64_t)-1);
        return true;
    }''')
 edits[path]=(before,s.encode())
 path=Path(root)/'bsd/kern/kern_prot.c';before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
 edits[path]=(before,data+b'\n'+(HERE/'ambient/identity_caps.inc').read_bytes())
 path=Path(root)/'bsd/kern/kern_exec.c';before,data=edits[path]
 anchor='\tif (rd_linux) os_atomic_or(&p->p_ladvflag, P_RDXNU_LINUX, relaxed);'
 s=replace_once(data.decode(),anchor,
  '\tif (rd_linux || (os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_LINUX))\n'
  '\t\trd_linux_cap_on_exec(p);\n'+anchor)
 edits[path]=(before,s.encode())
 path=Path(root)/'bsd/vfs/vfs_subr.c';before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
 anchor='\tuint32_t        fdelta;\n\n\tVATTR_INIT(&ova);'
 s=replace_once(data.decode(),anchor,'''\tuint32_t        fdelta;

    if ((posix_cred_get(vfs_context_ucred(ctx))->cr_flags & CRF_RDXNU_ID_RESTRICTED) &&
        (VATTR_IS_ACTIVE(vap, va_uid) || VATTR_IS_ACTIVE(vap, va_gid) ||
         VATTR_IS_ACTIVE(vap, va_uuuid) || VATTR_IS_ACTIVE(vap, va_guuid))) {
        return EPERM;
    }

\tVATTR_INIT(&ova);''')
 edits[path]=(before,s.encode())
 return edits
