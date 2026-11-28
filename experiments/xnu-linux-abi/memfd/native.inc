/* Anonymous native tmpfs vnodes. The backing mount never enters a pathname namespace. A native root vnode
 * reference supplies the metadata anchor required by Apple tmpfs; its
 * v_mountedhere is never changed. Nothing is created in /tmp or the rootfs.
 * Dup/fork share native fileglobs and the per-object seal mutex. */
#include <sys/filio.h>
#include <sys/random.h>
#include <sys/ubc.h>
LCK_GRP_DECLARE(rd_memfd_group,"rdxnu-memfd");
LCK_MTX_DECLARE(rd_memfd_mount_lock,&rd_memfd_group);
static vnode_t rd_memfd_root;
static int rd_memfd_mount_error;
static uint64_t rd_memfd_live;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_memfd_live,CTLFLAG_RD,&rd_memfd_live,"Live Linux anonymous file descriptions");
struct rd_memfd {struct fileops ops;lck_mtx_t lock;uint32_t seals;bool untracked_write_map;};
static int rd_memfd_close(struct fileglob *fg,vfs_context_t ctx)
{
    struct rd_memfd *m=__DECONST(struct rd_memfd *,fg->fg_ops);
    fg->fg_ops=&vnops;int error=vnops.fo_close(fg,ctx);
    lck_mtx_destroy(&m->lock,&rd_memfd_group);kfree_type(struct rd_memfd,m);os_atomic_dec(&rd_memfd_live,relaxed);return error;
}
bool rd_linux_memfd_fileglob(struct fileglob *fg)
{return fg->fg_ops->fo_close==rd_memfd_close;}
static int rd_memfd_ioctl(struct fileproc *fp,u_long cmd,caddr_t data,vfs_context_t ctx)
{
    if(cmd==FIONREAD||cmd==FIONBIO||cmd==FIOASYNC)return vnops.fo_ioctl(fp,cmd,data,ctx);
    return ENOTSUP;
}
bool rd_linux_memfd_fcntl_allowed(struct fileglob *fg,int cmd)
{
    if(!rd_linux_memfd_fileglob(fg))return true;
    return cmd==F_DUPFD||cmd==F_DUPFD_CLOEXEC||cmd==F_GETFD||cmd==F_SETFD||cmd==F_GETFL||cmd==F_SETFL;
}
static bool rd_memfd_has_writable_map(vnode_t vp)
{
    vnode_lock_spin(vp);
    bool mapped=ubc_is_mapped_writable(vp);
    vnode_unlock(vp);
    return mapped;
}

int rd_linux_memfd_map_begin(struct fileglob *fg,bool shared,int prot,int *maxprot)
{
    struct rd_memfd *m=__DECONST(struct rd_memfd *,fg->fg_ops);
    if(prot&VM_PROT_EXECUTE)return ENOTSUP;
    lck_mtx_lock(&m->lock);
    if(shared&&(m->seals&(8|16))){
        if(prot&VM_PROT_WRITE){lck_mtx_unlock(&m->lock);return EPERM;}
        *maxprot&=~VM_PROT_WRITE;
    }
    *maxprot&=~VM_PROT_EXECUTE;
    return 0;
}

void rd_linux_memfd_map_end(struct fileglob *fg,vnode_t vp,bool writable)
{
    struct rd_memfd *m=__DECONST(struct rd_memfd *,fg->fg_ops);
    /* Refuse a future write seal if a pager accepted a writable mapping
     * without reporting its lifetime through native UBC accounting. */
    if(writable&&!rd_memfd_has_writable_map(vp))m->untracked_write_map=true;
    lck_mtx_unlock(&m->lock);
}

int rd_linux_memfd_vwrite(struct fileproc *fp,vnode_t vp,struct uio *uio,int flags,vfs_context_t ctx)
{
    if(!rd_linux_memfd_fileglob(fp->fp_glob))return VNOP_WRITE(vp,uio,flags,ctx);
    struct rd_memfd *m=__DECONST(struct rd_memfd *,fp->fp_glob->fg_ops);
    lck_mtx_lock(&m->lock);int error=0;
    if(m->seals&(8|16))error=EPERM;
    if(!error&&(m->seals&4)){
        struct vnode_attr va;VATTR_INIT(&va);VATTR_WANTED(&va,va_data_size);
        error=vnode_getattr(vp,&va,ctx);
        if(!error){
            uint64_t offset=(flags&IO_APPEND)?va.va_data_size:(uint64_t)uio_offset(uio);
            uint64_t bytes=(uint64_t)uio_resid(uio);
            if(offset>va.va_data_size||bytes>va.va_data_size-offset)error=EPERM;
        }
    }
    if(!error)error=VNOP_WRITE(vp,uio,flags,ctx);
    lck_mtx_unlock(&m->lock);return error;
}
static int rd_memfd_truncate(struct fileproc *fp,vnode_t vp,off_t length,vfs_context_t ctx)
{
    if(!rd_linux_memfd_fileglob(fp->fp_glob))return truncate_internal(vp,length,fp->fp_glob->fg_cred,ctx,false);
    struct rd_memfd *m=__DECONST(struct rd_memfd *,fp->fp_glob->fg_ops);
    lck_mtx_lock(&m->lock);struct vnode_attr va;VATTR_INIT(&va);VATTR_WANTED(&va,va_data_size);
    int error=vnode_getattr(vp,&va,ctx);
    if(!error&&(((m->seals&2)&&(uint64_t)length<va.va_data_size)||((m->seals&4)&&(uint64_t)length>va.va_data_size)))error=EPERM;
    if(!error)error=truncate_internal(vp,length,fp->fp_glob->fg_cred,ctx,false);
    lck_mtx_unlock(&m->lock);return error;
}
int rd_linux_memfd_seals(proc_t p,int fd,int cmd,uint32_t seals,int32_t *result)
{
    struct fileproc *fp;int error=fp_lookup(p,fd,&fp,0);if(error)return error;
    if(!rd_linux_memfd_fileglob(fp->fp_glob)){fp_drop(p,fd,fp,0);return EINVAL;}
    struct rd_memfd *m=__DECONST(struct rd_memfd *,fp->fp_glob->fg_ops);
    lck_mtx_lock(&m->lock);
    if(cmd==1034)*result=(int32_t)m->seals;
    else if(seals&~31U)error=EINVAL;
    else if(!(fp->fp_glob->fg_flag&FWRITE)||(m->seals&1))error=EPERM;
    else if((seals&8)&&!(m->seals&8)&&(m->untracked_write_map||
        rd_memfd_has_writable_map(fp_get_data(fp))))error=EBUSY;
    else{m->seals|=seals;*result=0;}
    lck_mtx_unlock(&m->lock);fp_drop(p,fd,fp,0);return error;
}
static int rd_memfd_backing(proc_t p,vnode_t *root)
{
    lck_mtx_lock(&rd_memfd_mount_lock);
    if(rd_memfd_root){int e=vnode_getwithref(rd_memfd_root);if(!e)*root=rd_memfd_root;lck_mtx_unlock(&rd_memfd_mount_lock);return e;}
    if(rd_memfd_mount_error){int e=rd_memfd_mount_error;lck_mtx_unlock(&rd_memfd_mount_lock);return e;}
    /* The trusted root bootstrap initializes the private mount. Subsequent
     * creation is unprivileged and needs no visible tmpfs mount. */
    vfs_context_t ctx=vfs_context_current();int error=suser(vfs_context_ucred(ctx),NULL);
    if(error){lck_mtx_unlock(&rd_memfd_mount_lock);return ENOTSUP;}
    struct mmap_args map={.len=PAGE_SIZE,.prot=PROT_READ|PROT_WRITE,.flags=MAP_PRIVATE|MAP_ANON,.fd=-1};user_addr_t scratch=0;
    error=mmap(p,&map,&scratch);if(error){lck_mtx_unlock(&rd_memfd_mount_lock);return error;}
    extern uint64_t max_mem;struct rd_tmpfs_args args={.pages=(max_mem/PAGE_SIZE)/2,.nodes=(max_mem/PAGE_SIZE)/2};
    mount_t mp=NULL;bool mounted=false;vnode_t vp=NULLVP,anchor=NULLVP;bool anchor_ref=false;
    error=copyout(&args,scratch,sizeof(args));
    if(!error)error=vfs_rootmountalloc("tmpfs","rdxnu-memfd",&mp);
    if(!error){
        mp->mnt_flag&=~(MNT_RDONLY|MNT_ROOTFS);mp->mnt_flag|=MNT_NOSUID|MNT_NODEV;
        /* Apple tmpfs reads the covered vnode's metadata during mount.
         * Borrow the native boot root as a metadata anchor, without attaching
         * the private mount to its v_mountedhere or pinning an Arch volume. */
        lck_rw_lock_shared(&rootvnode_rw_lock);anchor=rootvnode;
        error=anchor?vnode_getwithref(anchor):ENOENT;lck_rw_unlock_shared(&rootvnode_rw_lock);
        if(!error){error=vnode_ref(anchor);anchor_ref=!error;vnode_put(anchor);}
        if(!error){mp->mnt_vnodecovered=anchor;error=VFS_MOUNT(mp,NULLVP,scratch,ctx);mounted=!error;}
        if(!error)error=VFS_ROOT(mp,&vp,ctx);
        if(!error){struct vnode_attr va;VATTR_INIT(&va);VATTR_SET(&va,va_mode,01777);VATTR_SET(&va,va_uid,0);VATTR_SET(&va,va_gid,0);error=VNOP_SETATTR(vp,&va,ctx);if(!error&&!VATTR_ALL_SUPPORTED(&va))error=ENOTSUP;}
        if(!error)error=vnode_ref(vp);
        if(!error){(void)VFS_START(mp,0,ctx);rd_memfd_root=vp;*root=vp;vfs_unbusy(mp);}
        else{
            if(vp)vnode_put(vp);
            int cleanup=mounted?VFS_UNMOUNT(mp,MNT_FORCE,ctx):0;
            vfs_unbusy(mp);
            /* Failed unmount retains filesystem ownership. Quarantine once;
             * never free a mount still referenced by the Apple driver. */
            if(cleanup){rd_memfd_mount_error=cleanup;goto backing_done;}
            if(anchor_ref)vnode_rele(anchor);
            mount_list_lock();mp->mnt_vtable->vfc_refcount--;mount_list_unlock();
            mount_lock_destroy(mp);
#if CONFIG_MACF
            mac_mount_label_destroy(mp);
#endif
            zfree(mount_zone,mp);
        }
    }
backing_done:
    struct munmap_args unmap={.addr=scratch,.len=PAGE_SIZE};int32_t ignored;(void)munmap(p,&unmap,&ignored);
    lck_mtx_unlock(&rd_memfd_mount_lock);return error;
}
int rd_linux_memfd_create(proc_t p,user_addr_t name,uint32_t flags,int32_t *result)
{
    /* Match the pre-MFD_EXEC ABI. New execute/hugetlb modes are not claimed. */
    if(flags&~3U)return EINVAL;
    char title[250];size_t length;int error=copyinstr(name,title,sizeof(title),&length);if(error==ENAMETOOLONG)return EINVAL;if(error)return error;
    vnode_t root=NULLVP;error=rd_memfd_backing(p,&root);if(error)return error;
    uint64_t random[2];read_random(random,sizeof(random));char leaf[64];snprintf(leaf,sizeof(leaf),"m-%016llx%016llx",random[0],random[1]);
    struct nameidata nd;NDINIT(&nd,LOOKUP,OP_OPEN,USEDVP|NOFOLLOW,UIO_SYSSPACE,CAST_USER_ADDR_T(leaf),vfs_context_current());nd.ni_dvp=root;
    struct vnode_attr va;VATTR_INIT(&va);VATTR_SET(&va,va_mode,0600);int mode=FREAD|FWRITE|O_CREAT|O_EXCL|O_NOFOLLOW;
    error=vn_open_auth(&nd,&mode,&va,NULLVP);if(error){vnode_put(root);return error;}
    vnode_t vp=nd.ni_vp;
    error=unlinkat_internal(vfs_context_current(),AT_FDCWD,root,CAST_USER_ADDR_T(leaf),UIO_SYSSPACE,0);vnode_put(root);
    if(!error){VATTR_INIT(&va);VATTR_SET(&va,va_mode,0777);error=VNOP_SETATTR(vp,&va,vfs_context_current());}
    struct rd_memfd *m=NULL;struct fileproc *fp=NULL;int fd=-1;
    if(!error){m=kalloc_type(struct rd_memfd,Z_WAITOK|Z_ZERO);if(!m)error=ENOMEM;}
    if(!error){m->ops=vnops;m->ops.fo_close=rd_memfd_close;m->ops.fo_ioctl=rd_memfd_ioctl;m->seals=(flags&2)?0:1;lck_mtx_init(&m->lock,&rd_memfd_group,LCK_ATTR_NULL);error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);}
    if(error){if(m){lck_mtx_destroy(&m->lock,&rd_memfd_group);kfree_type(struct rd_memfd,m);}vn_close(vp,FREAD|FWRITE,vfs_context_current());vnode_put(vp);return error;}
    fp->fp_glob->fg_ops=&m->ops;fp->fp_glob->fg_flag=FREAD|FWRITE;fp_set_data(fp,vp);if(flags&1)fp->fp_flags|=FP_CLOEXEC;vnode_put(vp);
    os_atomic_inc(&rd_memfd_live,relaxed);
    proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);*result=fd;return 0;
}
