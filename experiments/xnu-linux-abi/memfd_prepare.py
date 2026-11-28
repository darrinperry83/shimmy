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
    s=replace_once(s,'int\nmmap(proc_t p, struct mmap_args *uap, user_addr_t *retval)\n{',
      '''bool rd_linux_memfd_fileglob(struct fileglob *);
int rd_linux_memfd_map_begin(struct fileglob *,bool,int,int *);
void rd_linux_memfd_map_end(struct fileglob *,vnode_t,bool);

int
mmap(proc_t p, struct mmap_args *uap, user_addr_t *retval)
{''')
    s=replace_once(s,'\tint                     fpref = 0;',
      '\tint                     fpref = 0;\n    bool rd_memfd_locked=false;')
    s=replace_once(s,'\nmap_file_retry:',
      '''
        if(rd_linux_memfd_fileglob(fp->fp_glob)){
            error=rd_linux_memfd_map_begin(fp->fp_glob,(flags&MAP_SHARED)!=0,prot,&maxprot);
            if(error){vnode_put(vp);goto bad;}
            rd_memfd_locked=true;
        }
map_file_retry:''')
    s=replace_once(s,'\n\tif (!mapanon) {\n\t\t(void)vnode_put(vp);',
      '''\n    if(rd_memfd_locked){
        rd_linux_memfd_map_end(fp->fp_glob,vp,result==KERN_SUCCESS&&
            (flags&MAP_SHARED)&&(maxprot&VM_PROT_WRITE));
        rd_memfd_locked=false;
    }
\tif (!mapanon) {
\t\t(void)vnode_put(vp);''')
    s=replace_once(s,'\n\tif (fpref) {\n\t\tfp_drop(p, fd, fp, 0);',
      '\n    if(rd_memfd_locked)rd_linux_memfd_map_end(fp->fp_glob,vp,false);\n\tif (fpref) {\n\t\tfp_drop(p, fd, fp, 0);')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/kern/kern_descrip.c')
    anchor='\tSYS_FCNTL_DECLARE_VFS_CONTEXT(context);\n\n\tis64bit = proc_is64bit(p);'
    s=replace_once(s,anchor,'    extern bool rd_linux_memfd_fcntl_allowed(struct fileglob *,int);\n    if(!rd_linux_memfd_fcntl_allowed(fp->fp_glob,cmd))return sys_fcntl_out(p,fd,fp,ENOTSUP);\n'+anchor)
    edits[path]=(before,s.encode());return edits
