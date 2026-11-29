/* Descriptor-based mount contexts over unpublished native filesystems.
 * No hidden pathname or synthetic data store. XNU owns inode permissions,
 * quotas, file references, cwd and read-only enforcement. */
#include <kern/thread_call.h>
#include <kern/clock.h>
static LCK_GRP_DECLARE(rd_fs_group,"rdxnu-fscontext");
static uint64_t rd_fs_live,rd_fs_detached,rd_fs_cleanup_pending;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_fscontexts_live,CTLFLAG_RD,&rd_fs_live,"Live mount API contexts");
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_detached_mounts,CTLFLAG_RD,&rd_fs_detached,"Unpublished mount API filesystems");
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_mount_cleanup_pending,CTLFLAG_RD,&rd_fs_cleanup_pending,"Detached filesystems awaiting native unmount");
enum rd_fs_kind {RD_FS_TMPFS,RD_FS_PROC,RD_FS_SYS,RD_FS_DEV,RD_FS_PTS,RD_FS_BIND};
static const struct {
    const char *linux,*native;
} rd_fs_types[]={
    [RD_FS_TMPFS]={"tmpfs","tmpfs"},
    [RD_FS_PROC]={"proc","rdprocfs"},
    [RD_FS_SYS]={"sysfs","rdsysfs"},
    [RD_FS_DEV]={"devtmpfs","rddevfs"},
    [RD_FS_PTS]={"devpts","rddevpts"},
    [RD_FS_BIND]={NULL,"rdbindfs"},
};
struct rd_fscontext {
    os_refcnt_t refs;lck_mtx_t lock;struct rd_linux_domain *domain;
    enum rd_fs_kind kind;
    union {struct rd_tmpfs_args memory;struct rd_pts_args pts;} args;
    struct vnode_attr attributes;
    char source[MAXPATHLEN];
    bool has_source;
    mount_t mp;vnode_t root,anchor;thread_call_t cleanup;
    uint32_t initial_view_restrictions;
    bool mounted,mount_fd,attached,private_attached;int flags;bool pending_ro;
};
static void rd_fs_retain(struct rd_fscontext *fs){os_ref_retain(&fs->refs);}
static void rd_fs_free(struct rd_fscontext *fs)
{
    if(fs->anchor)vnode_rele(fs->anchor);
    rd_linux_domain_release(fs->domain);lck_mtx_destroy(&fs->lock,&rd_fs_group);
    (void)thread_call_free(fs->cleanup);kfree_type(struct rd_fscontext,fs);
    os_atomic_dec(&rd_fs_live,relaxed);
}
static void rd_fs_cleanup(thread_call_param_t first,thread_call_param_t second)
{
    (void)second;struct rd_fscontext *fs=first;
    /* Normal native unmount, never force. Open files and cwd may outlive all
     * context/mount descriptors; their native usecounts keep this alive. */
    int error=rd_dounmount(fs->mp,0,0,vfs_context_kernel(),true);
    if(error){uint64_t deadline;clock_interval_to_deadline(1,NSEC_PER_SEC,&deadline);
        thread_call_enter_delayed(fs->cleanup,deadline);return;}
    os_atomic_dec(&rd_fs_detached,relaxed);os_atomic_dec(&rd_fs_cleanup_pending,relaxed);
    rd_fs_free(fs);
}
static void rd_fs_release(void *object)
{
    struct rd_fscontext *fs=object;if(os_ref_release(&fs->refs))return;
    if(fs->root)vnode_rele(fs->root);
    if(fs->mp&&(!fs->attached||fs->private_attached)){
        os_atomic_inc(&rd_fs_cleanup_pending,relaxed);thread_call_enter(fs->cleanup);
    }
    else rd_fs_free(fs);
}
static struct rd_fscontext *rd_fs_allocate(proc_t p)
{
    struct rd_fscontext *fs=kalloc_type(struct rd_fscontext,Z_WAITOK|Z_ZERO);if(!fs)return NULL;
    os_ref_init(&fs->refs,NULL);lck_mtx_init(&fs->lock,&rd_fs_group,LCK_ATTR_NULL);
    fs->domain=rd_linux_domain_hold(p);fs->cleanup=thread_call_allocate(rd_fs_cleanup,fs);
    if(!fs->cleanup){rd_linux_domain_release(fs->domain);lck_mtx_destroy(&fs->lock,&rd_fs_group);kfree_type(struct rd_fscontext,fs);return NULL;}
    os_atomic_inc(&rd_fs_live,relaxed);return fs;
}
static int rd_fs_close(struct fileglob *fg,vfs_context_t ctx)
{(void)ctx;rd_fs_release(fg_get_data(fg));return 0;}
static const struct fileops rd_fs_ops={
    .fo_type=DTYPE_RDXNU_FSOPEN,.fo_read=rd_path_io,.fo_write=rd_path_io,
    .fo_ioctl=rd_path_ioctl,.fo_select=rd_path_select,.fo_close=rd_fs_close,
    .fo_kqfilter=rd_path_filter,.fo_drain=rd_path_drain,
};
static void rd_fs_publish_fd(proc_t p,struct fileproc *fp,int fd)
{proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);}
static int rd_fs_lookup(proc_t p,int fd,struct fileproc **fp,struct rd_fscontext **fs)
{
    int error=fp_lookup(p,fd,fp,0);if(error)return error;
    if((*fp)->fp_glob->fg_ops!=&rd_fs_ops){fp_drop(p,fd,*fp,0);return EBADF;}
    *fs=fp_get_data(*fp);
    if((*fs)->domain->identity!=rd_linux_domain_id(p)){fp_drop(p,fd,*fp,0);return EPERM;}
    return 0;
}
int rd_linux_fsopen(proc_t p,user_addr_t name,uint64_t flags,int32_t *result)
{
    if(flags&~1ULL)return EINVAL;
    char type[MFSNAMELEN];size_t length;int error=copyinstr(name,type,sizeof(type),&length);if(error)return error;
    error=rd_linux_mount_authorize(p);if(error)return error;
    /* ramfs and noswap must probe unavailable honestly: the Apple tmpfs
     * driver has not established a guarantee that it will never swap. */
    unsigned kind=0;
    for(;kind<sizeof(rd_fs_types)/sizeof(rd_fs_types[0]);kind++)
        if(rd_fs_types[kind].linux&&!strcmp(type,rd_fs_types[kind].linux))break;
    if(kind==sizeof(rd_fs_types)/sizeof(rd_fs_types[0]))return ENODEV;
    struct rd_fscontext *fs=rd_fs_allocate(p);if(!fs)return ENOMEM;
    fs->kind=(enum rd_fs_kind)kind;
    if(kind==RD_FS_TMPFS||kind==RD_FS_DEV)
        error=rd_tmpfs_options(0,&fs->args.memory,&fs->attributes,kind==RD_FS_DEV?0755:01777);
    else if(kind==RD_FS_PTS)fs->args.pts=rd_pts_defaults;
    struct fileproc *fp;int fd;
    if(!error)error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
    if(error){rd_fs_release(fs);return error;}
    fp->fp_glob->fg_ops=&rd_fs_ops;fp_set_data(fp,fs);if(flags&1)fp->fp_flags|=FP_CLOEXEC;
    rd_fs_publish_fd(p,fp,fd);*result=fd;return 0;
}
static int rd_fs_create(proc_t p,struct rd_fscontext *fs,vnode_t source)
{
    vfs_context_t ctx=vfs_context_current();
    int error=0;
    if(fs->kind==RD_FS_PROC||fs->kind==RD_FS_SYS)error=rd_rt_register(fs->kind==RD_FS_SYS);
    else if(fs->kind==RD_FS_DEV||fs->kind==RD_FS_PTS)error=rd_dev_register(fs->kind==RD_FS_PTS);
    else if(fs->kind==RD_FS_BIND)error=rd_bind_register();
    if(error)return error;

    const char *native=rd_fs_types[fs->kind].native;
    struct mmap_args map={.len=PAGE_SIZE,.prot=PROT_READ|PROT_WRITE,.flags=MAP_PRIVATE|MAP_ANON,.fd=-1};user_addr_t scratch=0;
    if(fs->kind==RD_FS_TMPFS||fs->kind==RD_FS_DEV||fs->kind==RD_FS_PTS){
        error=mmap(p,&map,&scratch);if(error)return error;
        size_t size=fs->kind==RD_FS_PTS?sizeof(fs->args.pts):sizeof(fs->args.memory);
        error=copyout(&fs->args,scratch,size);
    }
    mount_t mp=NULL;vnode_t anchor=NULLVP,root=NULLVP;bool mounted=false;
    if(!error)error=vfs_rootmountalloc(native,native,&mp);
    if(!error){
        mp->mnt_mount_id=os_atomic_inc_orig(&mount_unique_id,relaxed);
        mp->mnt_flag&=~(MNT_RDONLY|MNT_ROOTFS);mp->mnt_vfsstat.f_owner=kauth_cred_getuid(vfs_context_ucred(ctx));mp->mnt_vfsstat.f_mntonname[0]=0;
        lck_rw_lock_shared(&rootvnode_rw_lock);anchor=rootvnode;
        error=anchor?vnode_getwithref(anchor):ENOENT;lck_rw_unlock_shared(&rootvnode_rw_lock);
        if(!error){error=vnode_ref(anchor);vnode_put(anchor);if(error)anchor=NULLVP;}else anchor=NULLVP;
        if(!error){mp->mnt_vnodecovered=anchor;error=VFS_MOUNT(mp,source,scratch,ctx);mounted=!error;}
        if(!error)error=VFS_ROOT(mp,&root,ctx);
        if(!error&&(fs->kind==RD_FS_TMPFS||fs->kind==RD_FS_DEV)){
            error=VNOP_SETATTR(root,&fs->attributes,ctx);
            if(!error&&!VATTR_ALL_SUPPORTED(&fs->attributes))error=ENOTSUP;
        }
        if(!error&&fs->has_source)
            strlcpy(mp->mnt_vfsstat.f_mntfromname,fs->source,sizeof(mp->mnt_vfsstat.f_mntfromname));
#if CONFIG_MACF
        if(!error)error=mac_mount_check_mount_late(ctx,mp);
#endif
        if(!error)error=vnode_ref(root);
        if(!error){
            fs->root=root;
            fs->initial_view_restrictions=source?rd_linux_mntview_restrictions(p,vnode_mount(source)):0;
            (void)VFS_START(mp,0,ctx);
        }
        if(root)vnode_put(root);
        vfs_unbusy(mp);
        if(mounted){
            fs->mp=mp;fs->anchor=anchor;os_atomic_inc(&rd_fs_detached,relaxed);
            if(!error){error=rd_mount_track(mp,ctx);if(!error)rd_mount_set_unpublished(mp,true);}
        }
        else{
            if(anchor)vnode_rele(anchor);
            mount_list_lock();mp->mnt_vtable->vfc_refcount--;mount_list_unlock();mount_lock_destroy(mp);
#if CONFIG_MACF
            mac_mount_label_destroy(mp);
#endif
            zfree(mount_zone,mp);
        }
    }
    if(scratch){struct munmap_args unmap={.addr=scratch,.len=PAGE_SIZE};int32_t ignored;(void)munmap(p,&unmap,&ignored);}
    if(!error)fs->mounted=true;return error;
}
static int rd_fs_update(struct rd_fscontext *fs,int flags)
{
    int error=vnode_getwithref(fs->root);if(error)return error;
    error=mount_common(rd_fs_types[fs->kind].native,NULLVP,fs->root,NULL,USER_ADDR_NULL,flags|MNT_UPDATE,0,NULL,vfs_context_current(),NULL);
    vnode_put(fs->root);if(!error)fs->flags=flags;return error;
}

static int
rd_mntview_writer(vnode_t vp,void *argument)
{
    bool *busy=argument;
    if(vnode_vtype(vp)==VREG&&(vnode_writecount(vp)||ubc_is_mapped_writable(vp))){
        *busy=true;
        return VNODE_RETURNED_DONE;
    }
    return VNODE_RETURNED;
}

static int
rd_mntview_check_writers(mount_t mount)
{
    bool busy=false;
    int error=vnode_iterate(mount,VNODE_ITERATE_ALL,rd_mntview_writer,&busy);
    return error?error:busy?EBUSY:0;
}

static bool
rd_mntview_attr_selected(struct rd_mntview *view,struct rd_mntentry *entry,
    struct rd_mntentry *root,bool recursive)
{
    if(recursive)
        while(entry&&entry!=root)
            entry=rd_mntview_entry(view,vnode_mount(entry->covered));
    return entry==root;
}

/* The mount command lock keeps the attachments stable through validation.
 * Publish a recursive bind update together, after checking every mount. */
static int
rd_mntview_set_restrictions(proc_t p,vnode_t vnode,bool recursive,uint32_t set,uint32_t clear)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return ENOTSUP;
    struct rd_mntentry *root=rd_mntview_entry(view,vnode_mount(vnode));
    int error=0;
    if(!root||root->root!=vnode){
        error=EINVAL;
    }else if(strcmp(root->mount->mnt_vfsstat.f_fstypename,"rdbindfs")){
        struct rd_fscontext *fs=root->owner;
        /* A native tmpfs superblock is mutable only while this view owns
         * the sole attachment and no mount descriptor shares it. */
        if(recursive||!fs||fs->kind!=RD_FS_TMPFS||os_ref_get_count(&fs->refs)!=1){
            error=ENOTSUP;
        }else{
            uint32_t current=root->mount->mnt_flag&rd_bind_inherited_flags;
            uint32_t desired=(current&~clear)|set;
            if((desired&~current)&MNT_RDONLY)error=rd_mntview_check_writers(root->mount);
            if(!error&&desired!=current)error=rd_fs_update(fs,desired);
        }
    }else{
        for(struct rd_mntentry *entry=view->entries;entry&&!error;entry=entry->next){
            if(!rd_mntview_attr_selected(view,entry,root,recursive))continue;
            if(strcmp(entry->mount->mnt_vfsstat.f_fstypename,"rdbindfs"))error=ENOTSUP;
            else if((clear&~set&MNT_NOEXEC)&&(entry->mount->mnt_flag&MNT_NOEXEC))error=ENOTSUP;
            else if((set&MNT_RDONLY)&&!(entry->restrictions&MNT_RDONLY)&&!vfs_isrdonly(entry->mount))
                error=rd_mntview_check_writers(entry->mount);
        }
        if(!error){
            lck_mtx_lock(&view->lock);
            for(struct rd_mntentry *entry=view->entries;entry;entry=entry->next)
                if(rd_mntview_attr_selected(view,entry,root,recursive))
                    entry->restrictions=(entry->restrictions&~clear)|set;
            lck_mtx_unlock(&view->lock);
        }
    }
    rd_linux_mntns_release(&view->base);
    return error;
}

static int
rd_mntview_remount(proc_t p,vnode_t vnode,uint64_t flags)
{
    if(!(flags&4096))return ENOTSUP;
    const uint32_t preserved=MNT_NOSUID|MNT_NODEV|MNT_NOATIME|MNT_STRICTATIME;
    uint32_t desired=0;
    if(flags&2)desired|=MNT_NOSUID;
    if(flags&4)desired|=MNT_NODEV;
    if(flags&1024)desired|=MNT_NOATIME;
    if(flags&0x1000000)desired|=MNT_STRICTATIME;
    if((vnode_mount(vnode)->mnt_flag&preserved)!=desired)return ENOTSUP;
    uint32_t restrictions=0;
    if(flags&1)restrictions|=MNT_RDONLY;
    if(flags&8)restrictions|=MNT_NOEXEC;
    return rd_mntview_set_restrictions(p,vnode,false,restrictions,
        (MNT_RDONLY|MNT_NOEXEC)&~restrictions);
}

int rd_linux_fsconfig(proc_t p,int fd,uint64_t cmd,user_addr_t key,user_addr_t value,int64_t aux)
{
    /* An inherited context permits parameter construction after dropping
     * uid, as on Linux. Creating/reconfiguring the actual filesystem still
     * requires mount authority; the descriptor never grants that authority. */
    int error=0;if(cmd==6||cmd==7)error=rd_linux_mount_authorize(p);if(error)return error;
    struct fileproc *fp;struct rd_fscontext *fs;error=rd_fs_lookup(p,fd,&fp,&fs);if(error)return error;
    lck_mtx_lock(&fs->lock);
    if(aux||cmd>7)error=EINVAL;
    else if(cmd==6||cmd==7){
        if(key||value)error=EINVAL;
        else if(cmd==6){if(fs->mp)error=EBUSY;else error=rd_fs_create(p,fs,NULLVP);}
        else if(!fs->mount_fd)error=EBUSY;
        else error=rd_fs_update(fs,fs->pending_ro?(fs->flags|MNT_RDONLY):(fs->flags&~MNT_RDONLY));
    }else if(cmd==0||cmd==1){
        char option[32],text[MAXPATHLEN];size_t length;error=copyinstr(key,option,sizeof(option),&length);
        if(!error&&cmd==0&&value)error=EINVAL;
        if(!error&&cmd==1)error=copyinstr(value,text,sizeof(text),&length);
        if(!error&&cmd==0){
            if(!strcmp(option,"ro"))fs->pending_ro=true;
            else if(!strcmp(option,"rw"))fs->pending_ro=false;
            else if(fs->kind==RD_FS_PTS&&!fs->mp)error=rd_pts_option(&fs->args.pts,option,NULL);
            else error=EINVAL;
        }else if(!error){
            if(fs->mp)error=EBUSY;
            else if(!strcmp(option,"source")){
                if(fs->has_source)error=EINVAL;
                else{strlcpy(fs->source,text,sizeof(fs->source));fs->has_source=true;}
            }else if(fs->kind==RD_FS_PTS)error=rd_pts_option(&fs->args.pts,option,text);
            else if(fs->kind!=RD_FS_TMPFS&&fs->kind!=RD_FS_DEV)error=EINVAL;
            else{
                uint64_t n=0;error=rd_tmpfs_number(text,&n,!strcmp(option,"mode")?8:10,!strcmp(option,"size"));
                if(!error){
                    if(!strcmp(option,"mode")){if(n>07777)error=EINVAL;else VATTR_SET(&fs->attributes,va_mode,n);}
                    else if(!strcmp(option,"uid")){if(n>=UINT32_MAX)error=EINVAL;else VATTR_SET(&fs->attributes,va_uid,n);}
                    else if(!strcmp(option,"gid")){if(n>=UINT32_MAX)error=EINVAL;else VATTR_SET(&fs->attributes,va_gid,n);}
                    else if(!strcmp(option,"nr_inodes")){if(!n)error=ENOTSUP;else fs->args.memory.nodes=n;}
                    else if(!strcmp(option,"size")){if(!n)error=ENOTSUP;else if(n>UINT64_MAX-(PAGE_SIZE-1))error=EINVAL;else fs->args.memory.pages=(n+PAGE_SIZE-1)/PAGE_SIZE;}
                    else error=EINVAL;
                }
            }
        }
    }else error=ENOTSUP;
    lck_mtx_unlock(&fs->lock);fp_drop(p,fd,fp,0);return error;
}
static int
rd_fs_tree_fd(proc_t p,struct rd_fscontext *fs,bool cloexec,int32_t *result)
{
    int error=0;
    struct rd_path_link *link=NULL;struct fileproc *mfp;int mfd;
    if(!error){link=kalloc_type(struct rd_path_link,Z_WAITOK|Z_ZERO);if(!link)error=ENOMEM;}
    if(!error)error=vnode_ref(fs->root);
    if(!error){error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&mfp,&mfd,NULL,NULL);if(error)vnode_rele(fs->root);}
    if(!error){
        os_ref_retain(&fs->refs);link->ops=rd_path_ops;link->owner=fs;link->release=rd_fs_release;
        mfp->fp_glob->fg_ops=&link->ops;mfp->fp_glob->fg_flag=O_DIRECTORY;fp_set_data(mfp,fs->root);
        if(cloexec)mfp->fp_flags|=FP_CLOEXEC;
        fs->mount_fd=true;fs->pending_ro=!!(fs->flags&MNT_RDONLY);rd_fs_publish_fd(p,mfp,mfd);*result=mfd;
    }else if(link)kfree_type(struct rd_path_link,link);
    return error;
}

int
rd_linux_open_tree(proc_t p, int fd, user_addr_t path, uint64_t flags,
    int32_t *result)
{
    const unsigned clone=1, cloexec=0x80000, nofollow=0x100, noautomount=0x800;
    if (flags & ~(clone | cloexec | nofollow | noautomount))
        return ENOTSUP;
    if (!(flags & clone))
        return rd_linux_opath(p, fd, path,
            (flags & cloexec) | ((flags & nofollow) ? 0x8000 : 0), result);

    int error = rd_linux_mount_authorize(p);
    if (error)
        return error;
    struct nameidata nd;
    vfs_context_t ctx = vfs_context_current();
    NDINIT(&nd, LOOKUP, OP_MOUNT, (flags & nofollow ? NOFOLLOW : FOLLOW) |
        AUDITVNPATH1, UIO_USERSPACE64, path, ctx);
    error = nameiat(&nd, fd);
    if (error)
        return error;
    vnode_t source = nd.ni_vp;
    nameidone(&nd);
    struct rd_fscontext *fs = rd_fs_allocate(p);
    if (!fs) {
        vnode_put(source);
        return ENOMEM;
    }
    fs->kind = RD_FS_BIND;
    error = rd_fs_create(p, fs, source);
    vnode_put(source);
    if (!error) {
        fs->flags = fs->mp->mnt_flag & rd_bind_inherited_flags;
        error = rd_fs_tree_fd(p, fs, flags & cloexec, result);
    }
    rd_fs_release(fs);
    return error;
}

int rd_linux_fsmount(proc_t p,int fd,uint64_t flags,uint64_t attributes,int32_t *result)
{
    if(flags&~1ULL||attributes&~0x3fULL||(attributes&0x30)==0x30)return EINVAL;
    int error=rd_linux_mount_authorize(p);if(error)return error;
    struct fileproc *fp;struct rd_fscontext *fs;error=rd_fs_lookup(p,fd,&fp,&fs);if(error)return error;
    lck_mtx_lock(&fs->lock);if(!fs->mounted)error=EINVAL;else if(fs->mount_fd)error=EBUSY;
    int native=0;if((attributes&1)||fs->pending_ro)native|=MNT_RDONLY;if(attributes&2)native|=MNT_NOSUID;
    if(attributes&4)native|=MNT_NODEV;if(attributes&8)native|=MNT_NOEXEC;
    if(attributes&0x10)native|=MNT_NOATIME;if(attributes&0x20)native|=MNT_STRICTATIME;
    if(!error)error=rd_fs_update(fs,native);
    if(!error)error=rd_fs_tree_fd(p,fs,flags&1,result);
    lck_mtx_unlock(&fs->lock);fp_drop(p,fd,fp,0);return error;
}
static int
rd_fs_lookup_mount(proc_t p,int fd,struct fileproc **fp,struct rd_fscontext **fs)
{
    int error=fp_lookup(p,fd,fp,0);if(error)return error;
    const struct fileops *ops=(*fp)->fp_glob->fg_ops;
    if(ops!=&rd_path_ops&&ops->fo_close==rd_path_close){
        struct rd_path_link *link=__DECONST(struct rd_path_link *,ops);
        if(link->release==rd_fs_release){
            *fs=link->owner;
            if((*fs)->domain->identity==rd_linux_domain_id(p))return 0;
            error=EPERM;
        }
    }
    fp_drop(p,fd,*fp,0);
    return error?error:EBADF;
}
int
rd_linux_mount_setattr(proc_t p,int fd,user_addr_t path,uint64_t flags,
    user_addr_t address,uint64_t size)
{
    struct {uint64_t set,clear,propagation,userns;} attr;
    if(size!=sizeof(attr))return EINVAL;
    if(flags!=0x1000){
        const uint64_t nofollow=0x100,recursive=0x8000;
        if((flags&~(nofollow|recursive))||!rd_linux_has_mount_view(p))return ENOTSUP;
        int error=copyin(address,&attr,sizeof(attr));
        if(error)return error;
        if(attr.userns||attr.propagation||((attr.set|attr.clear)&~9ULL))return ENOTSUP;
        error=rd_linux_mount_authorize(p);if(error)return error;
        struct nameidata nd;
        NDINIT(&nd,LOOKUP,OP_MOUNT,flags&nofollow?NOFOLLOW:FOLLOW,UIO_USERSPACE64,
            path,vfs_context_current());
        error=nameiat(&nd,fd==-100?AT_FDCWD:fd);
        if(!error){
            uint32_t set=(attr.set&1?MNT_RDONLY:0)|(attr.set&8?MNT_NOEXEC:0);
            uint32_t clear=(attr.clear&1?MNT_RDONLY:0)|(attr.clear&8?MNT_NOEXEC:0);
            if(set|clear)
                error=rd_mntview_set_restrictions(p,nd.ni_vp,(flags&recursive)!=0,set,clear);
            else if(!vnode_isvroot(nd.ni_vp))error=EINVAL;
            vnode_put(nd.ni_vp);
            nameidone(&nd);
        }
        return error;
    }
    char empty;
    int error=copyin(path,&empty,1);
    if(error)return error;
    if(empty)return EINVAL;
    error=copyin(address,&attr,sizeof(attr));
    if(error)return error;
    if(attr.userns||(attr.propagation&&attr.propagation!=(1ULL<<18))||(attr.set&~0x3fULL)||(attr.clear&~0x7fULL))return ENOTSUP;
    if((attr.set&0x30)==0x30 || ((attr.set&0x30) && (attr.clear&0x70)!=0x70) ||
        ((attr.clear&0x70) && (attr.clear&0x70)!=0x70))return EINVAL;
    error=rd_linux_mount_authorize(p);if(error)return error;
    struct fileproc *fp;struct rd_fscontext *fs;
    error=rd_fs_lookup_mount(p,fd,&fp,&fs);if(error)return error;
    lck_mtx_lock(&fs->lock);
    if(fs->kind==RD_FS_BIND&&(attr.set||attr.clear))error=ENOTSUP;
    else if(fs->attached&&(attr.set||attr.clear))error=ENOTSUP;
    else{
        static const int native_flags[]={MNT_RDONLY,MNT_NOSUID,MNT_NODEV,MNT_NOEXEC,
            MNT_NOATIME,MNT_STRICTATIME};
        int native=fs->flags;
        for(unsigned i=0;i<sizeof(native_flags)/sizeof(native_flags[0]);i++){
            if(attr.clear&(1ULL<<i))native&=~native_flags[i];
            if(attr.set&(1ULL<<i))native|=native_flags[i];
        }
        if(fs->pending_ro)native|=MNT_RDONLY;
        if(native!=fs->flags)error=rd_fs_update(fs,native);
    }
    lck_mtx_unlock(&fs->lock);fp_drop(p,fd,fp,0);return error;
}
static int
rd_fs_stage_attachment(struct rd_fscontext *fs,struct rd_mntentry **slot,
    vnode_t covered)
{
    int error=vnode_ref(covered);
    if(error)return error;
    error=rd_mntentry_add(slot,fs->mp,fs->root,covered,fs);
    if(error){
        vnode_rele(covered);
        return error;
    }
    vnode_rele(fs->anchor);
    fs->anchor=covered;
    fs->mp->mnt_vnodecovered=covered;
    fs->attached=fs->private_attached=true;
    (*slot)->restrictions=fs->initial_view_restrictions;
    return 0;
}

static int
rd_fs_publish_private(struct rd_fscontext *fs,struct rd_mntview *view,vnode_t covered)
{
    struct rd_shared_attach {
        struct rd_shared_attach *next;
        struct rd_mntview *view;
        struct rd_mntentry *entry;
    } *pending=NULL;
    struct rd_mntentry *entry=NULL;
    mount_t parent=vnode_mount(covered);
    uint64_t group=rd_mntview_peer_group(view,parent);
    uint64_t child_group=group?++rd_mntview_next_peer:0;
    int error=0;
    lck_mtx_lock(&rd_mntviews_lock);
    if(group){
        struct rd_mntview *peer;
        LIST_FOREACH(peer,&rd_mntviews,registry){
            if(peer==view||rd_mntview_peer_group(peer,parent)!=group)continue;
            struct rd_shared_attach *item=kalloc_type(struct rd_shared_attach,Z_WAITOK|Z_ZERO);
            if(!item){error=ENOMEM;break;}
            item->view=peer;item->next=pending;pending=item;
            error=rd_mntentry_add(&item->entry,fs->mp,fs->root,covered,fs);
            if(error)break;
            item->entry->restrictions=fs->initial_view_restrictions;
            item->entry->peer_group=child_group;
        }
    }
    if(!error)error=rd_fs_stage_attachment(fs,&entry,covered);
    if(!error){
        entry->peer_group=child_group;
        lck_mtx_lock(&view->lock);
        entry->next=view->entries;
        view->entries=entry;
        lck_mtx_unlock(&view->lock);
        for(struct rd_shared_attach *item=pending;item;item=item->next){
            lck_mtx_lock(&item->view->lock);
            item->entry->next=item->view->entries;
            item->view->entries=item->entry;
            item->entry=NULL;
            lck_mtx_unlock(&item->view->lock);
        }
    }
    lck_mtx_unlock(&rd_mntviews_lock);
    while(pending){
        struct rd_shared_attach *item=pending;
        pending=item->next;
        if(item->entry)rd_mntentry_release(item->entry);
        kfree_type(struct rd_shared_attach,item);
    }
    return error;
}

static int
rd_fs_attach_private(struct rd_fscontext *fs,struct rd_mntview *view,
    struct nameidata *nd,vfs_context_t ctx)
{
    vnode_t covered=nd->ni_vp;
    bool directory=vnode_vtype(covered)==VDIR;
    if(directory!=(vnode_vtype(fs->root)==VDIR))return ENOTDIR;
    const char *type=rd_fs_types[fs->kind].native;
    int error=0;
    if(directory){
        error=prepare_coveredvp(covered,ctx,&nd->ni_cnd,type,0);
    }else{
        if(fs->kind!=RD_FS_BIND||
            (vnode_vtype(covered)!=VREG&&vnode_vtype(covered)!=VCHR))return ENOTSUP;
#if CONFIG_MACF
        error=mac_mount_check_mount(ctx,covered,&nd->ni_cnd,type);
#endif
    }
    if(error)return error;
    error=rd_fs_publish_private(fs,view,covered);
    if(directory){
        vnode_lock_spin(covered);
        CLR(covered->v_flag,VMOUNT);
        wakeup(&covered->v_flag);
        vnode_unlock(covered);
    }
    return error;
}

static int
rd_fs_attach(struct rd_fscontext *fs,int tofd,user_addr_t to)
{
    int error=0;
    if(fs->attached)error=ENOTSUP;
    else{
        vfs_context_t ctx=vfs_context_current();struct nameidata nd;
        NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|WANTPARENT|AUDITVNPATH1,UIO_USERSPACE64,to,ctx);error=nameiat(&nd,tofd);
        if(!error){
#ifdef CONFIG_IMGSRC_ACCESS
            struct rd_mntns *base=rd_linux_mntns_hold(vfs_context_proc(ctx));
            mount_t mp=fs->mp;vnode_t vp=nd.ni_vp;
            if(base)error=rd_fs_attach_private(fs,(struct rd_mntview *)base,&nd,ctx);
            else if(!(error=mount_begin_update(mp,ctx,0))){
                error=prepare_coveredvp(vp,ctx,&nd.ni_cnd,rd_fs_types[fs->kind].native,0);
                if(!error){
                    error=place_mount_and_checkdirs(mp,vp,ctx);
                    if(!error){strlcpy(mp->mnt_vfsstat.f_mntonname,nd.ni_cnd.cn_pnbuf,MAXPATHLEN);error=mount_list_add(mp);
                        if(error){undo_place_on_covered_vp(mp,vp);error=EBUSY;}}
                    if(error){mp->mnt_vnodecovered=fs->anchor;
                        vnode_lock_spin(vp);
                        if(vp->v_mountedhere==mp){vp->v_mountedhere=NULL;CLR(vp->v_flag,VMOUNTEDHERE);}
                        CLR(vp->v_flag,VMOUNT);wakeup(&vp->v_flag);vnode_unlock(vp);}
                    else{rd_mount_set_unpublished(mp,false);fs->attached=true;vnode_rele(fs->anchor);fs->anchor=NULLVP;os_atomic_dec(&rd_fs_detached,relaxed);}
                }
                mount_end_update(mp);
                if(!error){vfs_notify_mount(nd.ni_dvp);IOBSDMountChange(mp,kIOMountChangeMount);
#if CONFIG_MACF
                    mac_mount_notify_mount(ctx,mp);
#endif
                }
            }
            rd_linux_mntns_release(base);
#else
            error=ENOTSUP;
#endif
            vnode_put(nd.ni_vp);vnode_put(nd.ni_dvp);nameidone(&nd);
        }
    }
    return error;
}

int
rd_linux_mntview_tmpfs(proc_t p,user_addr_t to,user_addr_t options,uint64_t flags)
{
    const uint64_t supported=1|2|4|8|1024|0x1000000;
    if(flags&~supported)return ENOTSUP;
    if((flags&1024)&&(flags&0x1000000))return EINVAL;
    struct rd_fscontext *fs=rd_fs_allocate(p);
    if(!fs)return ENOMEM;
    int error=rd_tmpfs_options(options,&fs->args.memory,&fs->attributes,01777);
    if(!error)error=rd_fs_create(p,fs,NULLVP);
    int native=0;
    if(flags&1)native|=MNT_RDONLY;
    if(flags&2)native|=MNT_NOSUID;
    if(flags&4)native|=MNT_NODEV;
    if(flags&8)native|=MNT_NOEXEC;
    if(flags&1024)native|=MNT_NOATIME;
    if(flags&0x1000000)native|=MNT_STRICTATIME;
    if(!error&&native)error=rd_fs_update(fs,native);
    if(!error)error=rd_fs_attach(fs,AT_FDCWD,to);
    rd_fs_release(fs);
    return error;
}

int rd_linux_move_mount(proc_t p,int fromfd,user_addr_t from,int tofd,user_addr_t to,uint64_t flags)
{
    /* BENEATH and attached-tree moves need separate topology semantics. */
    if(flags!=4)return EINVAL;
    char empty[2];size_t length;int error=copyinstr(from,empty,sizeof(empty),&length);if(error)return error;if(*empty)return EINVAL;
    error=rd_linux_mount_authorize(p);if(error)return error;
    struct fileproc *fp;struct rd_fscontext *fs;
    error=rd_fs_lookup_mount(p,fromfd,&fp,&fs);if(error)return error;
    lck_mtx_lock(&fs->lock);
    error=rd_fs_attach(fs,tofd,to);
    lck_mtx_unlock(&fs->lock);fp_drop(p,fromfd,fp,0);return error;
}

int
rd_linux_bind_mount(proc_t p,user_addr_t from,user_addr_t to)
{
    int error=rd_linux_mount_authorize(p);
    if(error)return error;
    struct nameidata nd;
    vfs_context_t ctx=vfs_context_current();
    NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|AUDITVNPATH1,UIO_USERSPACE64,from,ctx);
    error=namei(&nd);
    if(error)return error;
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    bool shared_source=view&&rd_mntview_peer_group(view,vnode_mount(nd.ni_vp));
    if(view)rd_linux_mntns_release(&view->base);
    struct rd_fscontext *fs=rd_fs_allocate(p);
    if(shared_source)error=ENOTSUP;
    else if(!fs)error=ENOMEM;
    else{
        fs->kind=RD_FS_BIND;
        error=rd_fs_create(p,fs,nd.ni_vp);
        if(!error)error=rd_fs_attach(fs,AT_FDCWD,to);
    }
    if(fs)rd_fs_release(fs);
    vnode_put(nd.ni_vp);
    nameidone(&nd);
    return error;
}

/* Detach a leaf runtime mount from the namespace without revoking native open-file
 * or cwd references. Its eventual destruction uses the same non-forced
 * native unmount path as anonymous mount descriptors. */
static int rd_linux_detach_leaf(proc_t p,mount_t mp)
{
    const char *type=mp->mnt_vfsstat.f_fstypename;
    if(strcmp(type,"tmpfs")&&strcmp(type,"rdbindfs"))return ENOTSUP;
    struct rd_fscontext *owner=rd_fs_allocate(p);if(!owner)return ENOMEM;
    int error=0;mount_lock(mp);
    if(mp->mnt_lflag&(MNT_LUNMOUNT|MNT_LMOUNT|MNT_LDEAD))error=EBUSY;
    else if(rd_linux_mount_unpublished(mp)||(mp->mnt_flag&MNT_ROOTFS)||!mp->mnt_vnodecovered)error=EINVAL;
    if(!error)mp->mnt_lflag|=MNT_LMOUNT;mount_unlock(mp);
    if(error){rd_fs_release(owner);return error;}
    lck_rw_lock_exclusive(&mp->mnt_rwlock);
    /* Guest mount/move/unmount are serialized by rd_mount_commands. Reject
     * trees until recursive detach and descendant ownership are implemented. */
    mount_t child;mount_list_lock();
    TAILQ_FOREACH(child,&mountlist,mnt_list)
        if(child!=mp&&child->mnt_vnodecovered&&vnode_mount(child->mnt_vnodecovered)==mp){error=ENOTSUP;break;}
    mount_list_unlock();
    vnode_t covered=mp->mnt_vnodecovered;
    if(!error){
        rd_mount_set_unpublished(mp,true);
        vnode_lock_spin(covered);
        if(covered->v_mountedhere!=mp)error=EINVAL;
        else{
            /* Keep the mount-owned usecount and covered pointer as a private
             * metadata anchor. A slow '..' lookup already in flight must
             * never encounter a NULL/freed covered vnode. New Linux lookups
             * treat an unpublished root as its own parent. */
            covered->v_mountedhere=NULL;CLR(covered->v_flag,VMOUNTEDHERE|VMOUNT);
            wakeup(&covered->v_flag);
        }
        vnode_unlock(covered);
        if(error)rd_mount_set_unpublished(mp,false);
    }
    if(!error){
        mp->mnt_realrootvp=NULLVP;
        name_cache_lock();mount_generation++;name_cache_unlock();
        mount_list_remove(mp);
        owner->mp=mp;owner->anchor=covered;owner->mounted=true;
        os_atomic_inc(&rd_fs_detached,relaxed);
    }
    mount_lock(mp);mp->mnt_lflag&=~MNT_LMOUNT;mount_unlock(mp);
    lck_rw_done(&mp->mnt_rwlock);
    rd_fs_release(owner);return error;
}
