"""Native anonymous tmpfs byte I/O and enforced descriptor-shared seals."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
    root=Path(root)
    def read(relative):
        path=root/relative
        before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes())
        return path,before,data.decode()
    path,before,s=read('bsd/kern/rdxnu_linux_exec.h')
    s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'memfd/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
    s=replace_once(s,'    else if(nr==29){','    else if(nr==279||(nr==25&&(get_saved_state_reg(state,1)==1033||get_saved_state_reg(state,1)==1034)))value=rd_linux_memfd_dispatch(p,state,nr);\n    else if(nr==29){')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/vfs/vfs_syscalls.c')
    s=replace_once(s,'static int\ntruncate_validate_common(', 'static int rd_memfd_truncate(struct fileproc *,vnode_t,off_t,vfs_context_t);\nstatic int\ntruncate_validate_common(')
    s=replace_once(s,'\terror = truncate_internal(vp, uap->length, fp->fp_glob->fg_cred,\n\t    vfs_context_current(), false);','\terror = rd_memfd_truncate(fp,vp,uap->length,vfs_context_current());')
    s+='\n'+(HERE/'memfd/native.inc').read_text()
    s=replace_once(s,'int rd_linux_procfd_resolve(vnode_t link,vnode_t *out,vfs_context_t ctx)', 'bool rd_linux_memfd_fileglob(struct fileglob *);\nint rd_linux_procfd_resolve(vnode_t link,vnode_t *out,vfs_context_t ctx)')
    s=replace_once(s,'    error=vnode_getwithref(target);fp_drop(p,node->fd,fp,0);','    if(rd_linux_memfd_fileglob(fp->fp_glob)){fp_drop(p,node->fd,fp,0);return EPERM;}\n    error=vnode_getwithref(target);fp_drop(p,node->fd,fp,0);')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/vfs/vfs_vnops.c')
    s=replace_once(s,'const struct fileops vnops = {','int rd_linux_memfd_vwrite(struct fileproc *,vnode_t,struct uio *,int,vfs_context_t);\nconst struct fileops vnops = {')
    s=replace_once(s,'\terror = VNOP_WRITE(vp, uio, ioflag, ctx);','\terror = rd_linux_memfd_vwrite(fp,vp,uio,ioflag,ctx);')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/kern/kern_mman.c')
    s=replace_once(s,'\t\tfpref = 1;\n\t\tswitch (FILEGLOB_DTYPE(fp->fp_glob)) {','\t\tfpref = 1;\n        extern bool rd_linux_memfd_fileglob(struct fileglob *);\n        if(rd_linux_memfd_fileglob(fp->fp_glob)){error=ENOTSUP;goto bad;}\n\t\tswitch (FILEGLOB_DTYPE(fp->fp_glob)) {')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/kern/kern_descrip.c')
    anchor='\tSYS_FCNTL_DECLARE_VFS_CONTEXT(context);\n\n\tis64bit = proc_is64bit(p);'
    s=replace_once(s,anchor,'    extern bool rd_linux_memfd_fcntl_allowed(struct fileglob *,int);\n    if(!rd_linux_memfd_fcntl_allowed(fp->fp_glob,cmd))return sys_fcntl_out(p,fd,fp,ENOTSUP);\n'+anchor)
    edits[path]=(before,s.encode());return edits
