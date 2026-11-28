"""Native named VFS events for directory, deletion and rename inotify watches."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
    path=root/'bsd/vfs/kpi_vfs.c';before,data=edits.get(path,(path.read_bytes(),path.read_bytes()));s=data.decode()
    s=replace_once(s,'static errno_t post_rename(','''void rd_linux_inotify_vfs_create(vnode_t,vnode_t,struct componentname *);
void rd_linux_inotify_vfs_remove(vnode_t,vnode_t,struct componentname *,vfs_context_t);
void rd_linux_inotify_vfs_rename(vnode_t,vnode_t,struct componentname *,vnode_t,vnode_t,struct componentname *,vfs_context_t);
void rd_linux_inotify_vfs_write(vnode_t);
void rd_linux_inotify_vfs_attrib(vnode_t);
static errno_t post_rename(''')
    def section(name,old,new):
        nonlocal s
        a=s.index('\n'+name+'(');b=s.index('\n}',a)+2;part=s[a:b]
        part=replace_once(part,old,new);s=s[:a]+part+s[b:]
    for name in ['VNOP_CREATE','VNOP_MKDIR','VNOP_MKNOD','VNOP_SYMLINK']:
        section(name,'\treturn _err;', '\tif(!_err&&*vpp)rd_linux_inotify_vfs_create(dvp,*vpp,cnp);\n\treturn _err;')
    section('VNOP_COMPOUND_MKDIR','\treturn _err;', '\tif(!_err&&*vpp)rd_linux_inotify_vfs_create(dvp,*vpp,&ndp->ni_cnd);\n\treturn _err;')
    section('VNOP_COMPOUND_OPEN','\tdid_create = (*a.a_status & COMPOUND_OPEN_STATUS_DID_CREATE);', '\tdid_create = (*a.a_status & COMPOUND_OPEN_STATUS_DID_CREATE);\n    if(!_err&&did_create&&*vpp)rd_linux_inotify_vfs_create(dvp,*vpp,cnp);')
    for name in ['VNOP_REMOVE','VNOP_RMDIR']:
        anchor='\t_err = (*'+('dvp' if name=='VNOP_REMOVE' else 'vp')+'->v_op['+('vnop_remove_desc' if name=='VNOP_REMOVE' else 'vnop_rmdir_desc')+'.vdesc_offset])(&a);'
        section(name,anchor,anchor+'\n    if(!_err)rd_linux_inotify_vfs_remove(dvp,vp,cnp,ctx);')
    for name,desc in [('VNOP_COMPOUND_REMOVE','vnop_compound_remove_desc'),('VNOP_COMPOUND_RMDIR','vnop_compound_rmdir_desc')]:
        anchor='\t_err = (*dvp->v_op['+desc+'.vdesc_offset])(&a);'
        section(name,anchor,anchor+'\n    if(!_err&&*vpp)rd_linux_inotify_vfs_remove(dvp,*vpp,&ndp->ni_cnd,ctx);')
    for name in ['VNOP_RENAME','VNOP_RENAMEX']:
        section(name,'\treturn post_rename(fdvp, fvp, tdvp, tvp);', '\trd_linux_inotify_vfs_rename(fdvp,fvp,fcnp,tdvp,tvp,tcnp,ctx);\n\treturn post_rename(fdvp, fvp, tdvp, tvp);')
    anchor='\t_err = (*fdvp->v_op[vnop_compound_rename_desc.vdesc_offset])(&a);'
    section('VNOP_COMPOUND_RENAME',anchor,anchor+'\n    if(!_err)rd_linux_inotify_vfs_rename(fdvp,*fvpp,fcnp,tdvp,*tvpp,tcnp,ctx);')
    section('VNOP_WRITE','\t_err = (*vp->v_op[vnop_write_desc.vdesc_offset])(&a);','\tuser_ssize_t rd_before=uio_resid(uio);\n\t_err = (*vp->v_op[vnop_write_desc.vdesc_offset])(&a);\n    if(uio_resid(uio)<rd_before)rd_linux_inotify_vfs_write(vp);')
    anchor='\t_err = (*vp->v_op[vnop_setattr_desc.vdesc_offset])(&a);'
    section('VNOP_SETATTR',anchor,anchor+'''
    if(!_err&&(VATTR_IS_ACTIVE(vap,va_mode)||VATTR_IS_ACTIVE(vap,va_uid)||
        VATTR_IS_ACTIVE(vap,va_gid)||VATTR_IS_ACTIVE(vap,va_flags)||
        VATTR_IS_ACTIVE(vap,va_access_time)||VATTR_IS_ACTIVE(vap,va_modify_time)))
        rd_linux_inotify_vfs_attrib(vp);''')
    edits[path]=(before,s.encode())
    path=root/'bsd/kern/kern_sig.c';before,data=edits[path];edits[path]=(before,data+b'\n'+(HERE/'inotify/vfs.inc').read_bytes())
    return edits
