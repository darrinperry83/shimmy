/* Native permission checks against real/effective credentials. A held vnode is
 * authoritative for AT_EMPTY_PATH, including after unlink; no proc-fd reopen. */
int rd_linux_access(proc_t p,int fd,user_addr_t path,uint32_t mode,uint32_t flags)
{
    if((mode&~7U)||(flags&~0x1300U))return EINVAL;
    char first;if(copyin(path,&first,1))return EFAULT;
    int native=((flags&0x100)?AT_SYMLINK_NOFOLLOW:0)|((flags&0x200)?AT_EACCESS:0);
    vfs_context_t ctx=vfs_context_current();
    if(first||!(flags&0x1000))return faccessat_internal(ctx,fd,path,(int)mode,native,UIO_USERSPACE);
    if(fd==AT_FDCWD)return faccessat_internal(ctx,fd,CAST_USER_ADDR_T("."),(int)mode,native,UIO_SYSSPACE);
    struct fileproc *fp=NULL;int error=fp_lookup(p,fd,&fp,0);if(error)return error;
    vnode_t vp=NULLVP;
    if(FILEGLOB_DTYPE(fp->fp_glob)!=DTYPE_VNODE)error=ENOTSUP;
    else{vp=(vnode_t)fp_get_data(fp);error=vnode_getwithref(vp);}
    fp_drop(p,fd,fp,0);if(error)return error;
    struct vfs_context context=*ctx;
    if(!(flags&0x200))context.vc_ucred=kauth_cred_copy_real(ctx->vc_ucred);
    error=access1(vp,NULLVP,(int)mode,&context);
    if(!(flags&0x200))kauth_cred_unref(&context.vc_ucred);
    vnode_put(vp);return error;
}
