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
#define CRF_RDXNU_CAP_PERMITTED 0x00003000
#define RDXNU_CAP_NATIVE_SET   0x1c1U /* CHOWN, SETGID, SETUID, SETPCAP */
#define CRF_RDXNU_BOUND_DENY   (RDXNU_CAP_NATIVE_SET << 16)
#define CRF_RDXNU_NO_ROOT_OVERRIDE 0x02000000
#define CRF_RDXNU_BOUND_APPLIED    0x04000000
/* Retained CHOWN and the compact SETGID/SETUID/SETPCAP bits after exec. */
#define CRF_RDXNU_EXEC_CAPS        0x78000000''')
 edits[path]=(before,s.encode())
 path=Path(root)/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
 s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'ambient/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
 s=replace_once(s,'    else if(nr==136)', '    else if(nr==90||nr==91)value=rd_linux_caps(p,state,nr==91);\n    else if(nr==167&&get_saved_state_reg(state,0)==47)value=rd_linux_empty_ambient(state);\n    else if(nr==167&&(get_saved_state_reg(state,0)==7||get_saved_state_reg(state,0)==8||get_saved_state_reg(state,0)==23||get_saved_state_reg(state,0)==24||get_saved_state_reg(state,0)==27||get_saved_state_reg(state,0)==28))value=rd_linux_cap_prctl(p,state);\n    else if(nr==136)')
 s=replace_once(s,'    uint64_t nr = get_saved_state_reg(state, 8);',
  '''    uint64_t nr = get_saved_state_reg(state, 8);
    if (!rd_linux_cap_dispatch_allowed(nr,get_saved_state_reg(state,0),get_saved_state_reg(state,1))) {
        set_saved_state_reg(state,0,(uint64_t)-1);
        return true;
    }''')
 edits[path]=(before,s.encode())
 path=Path(root)/'bsd/kern/kern_prot.c';before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
 s=replace_once(data.decode(),'suser(kauth_cred_t cred, u_short *acflag)\n{\n\tif (kauth_cred_getuid(cred) == 0) {',
  'suser(kauth_cred_t cred, u_short *acflag)\n{\n\tif (kauth_cred_issuser(cred)) {')
 s=replace_once(s,'int\nsetgroups_internal(proc_t p, u_int ngrp, gid_t *newgroups, uid_t gmuid)',
  'bool rd_linux_cap_authorize(kauth_cred_t,unsigned);\nint\nsetgroups_internal(proc_t p, u_int ngrp, gid_t *newgroups, uid_t gmuid)')
 start=s.index('int\nsetgroups_internal(proc_t p,')
 end=s.index('\n\treturn 0;\n}',start)
 groups=s[start:end]
 groups=replace_once(groups,'error = proc_suser(p);',
  '''bool rd_linux = os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_LINUX;
\terror = rd_linux ? 0 : proc_suser(p);''')
 groups=replace_once(groups,'kauth_cred_derive_t fn = ^bool (kauth_cred_t parent __unused, kauth_cred_t model) {',
  '''__block bool rd_denied = false;
\tkauth_cred_derive_t fn = ^bool (kauth_cred_t parent, kauth_cred_t model) {
\t\trd_denied = rd_linux && !rd_linux_cap_authorize(parent, 0x40U);
\t\tif (rd_denied) {
\t\t\treturn false;
\t\t}''')
 s=s[:start]+groups+'\n\tif (rd_denied) {\n\t\treturn EPERM;\n\t}'+s[end:]
 edits[path]=(before,s.encode()+b'\n'+(HERE/'ambient/identity_caps.inc').read_bytes())
 path=Path(root)/'bsd/kern/kern_credential.c';before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
 s=replace_once(data.decode(),'kauth_cred_issuser(kauth_cred_t cred)\n{\n\treturn kauth_cred_getuid(cred) == 0;',
  '''kauth_cred_issuser(kauth_cred_t cred)
{
    return kauth_cred_getuid(cred)==0&&!(posix_cred_get(cred)->cr_flags&CRF_RDXNU_NO_ROOT_OVERRIDE);''')
 edits[path]=(before,s.encode())
 path=Path(root)/'bsd/kern/kern_exec.c';before,data=edits[path]
 anchor='\tif (rd_linux) os_atomic_or(&p->p_ladvflag, P_RDXNU_LINUX, relaxed);'
 s=replace_once(data.decode(),anchor,
  '\tif (rd_linux || (os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_LINUX))\n'
  '\t\trd_linux_cap_on_exec(p);\n'+anchor)
 anchor='\t/* A restricted Linux task cannot acquire Mach-O entitlements. */'
 s=replace_once(s,anchor,'''    if(os_atomic_load(&p->p_ladvflag,acquire)&P_RDXNU_LINUX){
        kauth_cred_t rd_cred=kauth_cred_proc_ref(p);
        unsigned rd_denied=posix_cred_get(rd_cred)->cr_flags&CRF_RDXNU_BOUND_DENY;
        kauth_cred_unref(&rd_cred);
        if(rd_denied&&!rd_linux){error=EPERM;goto bad;}
    }
'''+anchor)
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
 s=replace_once(s,'int\nvnode_authattr(vnode_t vp, struct vnode_attr *vap, kauth_action_t *actionp, vfs_context_t ctx)',
  'bool rd_linux_cap_authorize(kauth_cred_t,unsigned);\nint\nvnode_authattr(vnode_t vp, struct vnode_attr *vap, kauth_action_t *actionp, vfs_context_t ctx)')
 start=s.index('\t/*\n\t * Validate ownership information.\n')
 end=s.index('\t/*\n\t * Owner UUID being set or changed.',start)
 ownership=s[start:end].replace('!has_priv_suser','!rd_can_chown')
 s=s[:start]+'''    bool rd_can_chown=has_priv_suser||
        ((posix_cred_get(cred)->cr_flags&CRF_RDXNU_NO_ROOT_OVERRIDE)&&
        !VATTR_IS_ACTIVE(vap,va_uuuid)&&!VATTR_IS_ACTIVE(vap,va_guuid)&&
        rd_linux_cap_authorize(cred,1U));

'''+ownership+s[end:]
 s=replace_once(s,'if (chowner || chgroup || clear_suid || clear_sgid) {\n\t\tif (has_priv_suser) {',
  'if (chowner || chgroup || clear_suid || clear_sgid) {\n\t\tif (rd_can_chown) {')
 edits[path]=(before,s.encode())
 return edits
