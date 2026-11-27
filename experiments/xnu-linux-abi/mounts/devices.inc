/* Linux device namespace, native XNU vnodes and cdevsw operations. Never expose
 * the host's complete devfs or use Linux device numbers to index cdevsw. */
#include <miscfs/specfs/specdev.h>
#include <sys/ttycom.h>
#include <sys/termios.h>
static LCK_GRP_DECLARE(rd_dev_group,"rd_linux_devices");
struct rd_dev_mount;
struct rd_dev_node {
    struct rd_dev_mount *fs;vnode_t vp;uint32_t vid;unsigned refs,parent;
    uint64_t ino;bool used,deleted,creating,full,hidden,master,slave,pty_open,pty_locked;
    unsigned peer,pty_index;vnode_t backing;enum vtype type;
    mode_t mode;uid_t uid;gid_t gid;dev_t native_dev,linux_dev;
    char name[256],link[256];struct timespec changed;
};
struct rd_dev_mount {bool pts;struct rd_pts_args pty;mount_t mp;vnode_t root;uint64_t domain,next_ino;unsigned capacity;
    lck_mtx_t lock;struct rd_dev_node *nodes;struct rd_linux_domain *console_domain;};
static int (**rd_dev_ops)(void *);
/* Translate a controlling native tty through this domain's actual device
 * mounts. Native device numbers must never be reported as Linux numbers. */
struct rd_rt_tty_lookup {uint64_t domain;dev_t native;uint32_t linux;};
static int rd_rt_tty_lookup_one(mount_t mp,void *argument)
{
    struct rd_rt_tty_lookup *query=argument;
    const char *type=mp->mnt_vfsstat.f_fstypename;
    if(strcmp(type,"rddevfs")&&strcmp(type,"rddevpts"))return VFS_RETURNED;
    struct rd_dev_mount *fs=vfs_fsprivate(mp);
    if(!fs||fs->domain!=query->domain)return VFS_RETURNED;
    lck_mtx_lock(&fs->lock);
    for(unsigned i=0;i<fs->capacity;i++){
        struct rd_dev_node *node=&fs->nodes[i];
        if(node->used&&!node->deleted&&node->type==VCHR&&!node->master&&node->native_dev==query->native){
            unsigned maj=major(node->linux_dev),min=minor(node->linux_dev);
            query->linux=(min&255)|(maj<<8)|((min&~255U)<<12);break;
        }
    }
    lck_mtx_unlock(&fs->lock);return VFS_RETURNED;
}
static uint32_t rd_rt_tty_device(proc_t observer,dev_t native)
{
    struct rd_rt_tty_lookup query={.domain=rd_linux_domain_id(observer),.native=native};
    (void)vfs_iterate(0,rd_rt_tty_lookup_one,&query);return query.linux;
}
static struct rd_dev_node *rd_dev_allocate_locked(struct rd_dev_mount *,unsigned,const char *,size_t,enum vtype,mode_t,uid_t,gid_t);
static int rd_pts_clone(struct rd_dev_mount *,vnode_t,struct componentname *,vnode_t *);
static int rd_pts_open(struct vnop_open_args *);
static int rd_pts_close(struct vnop_close_args *);
static int rd_dev_ioctl(struct vnop_ioctl_args *);
/* Kernel credentials do not override namei's current-process chroot. Explicitly
 * start these private driver-registry lookups at the native root: looking up
 * /dev/null through the Linux root while /dev is VMOUNT would deadlock on our
 * own unpublished mount. No user-controlled path enters this helper. */
static int rd_dev_host_lookup(const char *path,vnode_t *out)
{
    *out=NULLVP;vnode_t root=rootvnode;int error=vnode_getwithref(root);if(error)return error;
    struct nameidata nd;NDINIT(&nd,LOOKUP,OP_LOOKUP,FOLLOW,UIO_SYSSPACE,CAST_USER_ADDR_T(path),vfs_context_kernel());
    nd.ni_flag|=NAMEI_ROOTDIR;nd.ni_rootdir=root;
    error=namei(&nd);if(!error){*out=nd.ni_vp;nameidone(&nd);}vnode_put(root);return error;
}
static int rd_dev_access(struct rd_dev_mount *fs,vfs_context_t ctx)
{
    proc_t p=vfs_context_proc(ctx);if(rd_linux_domain_id(p)==fs->domain)return 0;
    return !(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)?suser(vfs_context_ucred(ctx),NULL):EACCES;
}
/* Called with the namespace mutex. Keep a transient metadata reference while
 * dropping it for native vnode allocation, drain/reclaim or reference waits. */
static int rd_dev_get_locked(struct rd_dev_node *node,vnode_t parent,struct componentname *cn,vnode_t *out)
{
    struct rd_dev_mount *fs=node->fs;int error=0;*out=NULLVP;node->refs++;
    for(unsigned retries=0;retries<16;retries++){
        if(node->deleted){error=ENOENT;break;}
        if(node->creating){msleep(node,&fs->lock,PRIBIO,"rddevnode",NULL);continue;}
        if(node->vp){vnode_t vp=node->vp;uint32_t vid=node->vid;vnode_hold(vp);lck_mtx_unlock(&fs->lock);
            error=vnode_getwithvid_drainok(vp,vid);vnode_drop(vp);lck_mtx_lock(&fs->lock);
            if(!error){if(node->deleted){lck_mtx_unlock(&fs->lock);vnode_put(vp);lck_mtx_lock(&fs->lock);error=ENOENT;}else *out=vp;break;}
            if(error==ENODEV)break;continue;
        }
        node->creating=true;lck_mtx_unlock(&fs->lock);
        struct vnode_fsparam args={.vnfs_mp=fs->mp,.vnfs_vtype=node->type,.vnfs_str="rdlinux-devices",
            .vnfs_dvp=parent,.vnfs_fsnode=node,.vnfs_vops=rd_dev_ops,.vnfs_markroot=node==fs->nodes,
            .vnfs_rdev=node->native_dev,.vnfs_cnp=cn,.vnfs_flags=VNFS_NOCACHE|VNFS_CANTCACHE};
        vnode_t vp=NULLVP;error=vnode_create(VNCREATE_FLAVOR,VCREATESIZE,&args,&vp);
        if(!error){vnode_settag(vp,VT_OTHER);vnode_setneedinactive(vp);}
        lck_mtx_lock(&fs->lock);node->creating=false;
        if(!error){node->vp=vp;node->vid=vnode_vid(vp);*out=vp;}
        wakeup(node);break;
    }
    if(!error&&!*out)error=EAGAIN;node->refs--;return error;
}
static int rd_dev_reclaim(struct vnop_reclaim_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;
    lck_mtx_lock(&fs->lock);if(node->vp==ap->a_vp)node->vp=NULLVP;vnode_clearfsnode(ap->a_vp);
    vnode_t backing=node->backing;node->backing=NULLVP;if(node->hidden)node->deleted=true;
    lck_mtx_unlock(&fs->lock);if(backing)vnode_rele(backing);return 0;
}
static int rd_dev_inactive(struct vnop_inactive_args *ap)
{if(!vnode_isvroot(ap->a_vp))vnode_recycle(ap->a_vp);return 0;}
static int rd_dev_lookup(struct vnop_lookup_args *ap)
{
    *ap->a_vpp=NULLVP;struct rd_dev_node *parent=vnode_fsnode(ap->a_dvp);struct rd_dev_mount *fs=parent->fs;
    int error=rd_dev_access(fs,ap->a_context);if(error)return error;
    if(fs->pts&&rd_rt_name(ap->a_cnp,"ptmx")&&ap->a_cnp->cn_nameiop==LOOKUP)
        return rd_pts_clone(fs,ap->a_dvp,ap->a_cnp,ap->a_vpp);
    lck_mtx_lock(&fs->lock);struct rd_dev_node *node=NULL;
    if(rd_rt_name(ap->a_cnp,"."))node=parent;
    else if(rd_rt_name(ap->a_cnp,".."))node=&fs->nodes[parent->parent];
    else for(unsigned i=1;i<fs->capacity;i++)if(fs->nodes[i].used&&!fs->nodes[i].deleted&&!fs->nodes[i].hidden&&
        fs->nodes[i].parent==(unsigned)(parent-fs->nodes)&&rd_rt_name(ap->a_cnp,fs->nodes[i].name)){node=&fs->nodes[i];break;}
    if(node)error=rd_dev_get_locked(node,ap->a_dvp,ap->a_cnp,ap->a_vpp);
    else error=(ap->a_cnp->cn_nameiop==CREATE||ap->a_cnp->cn_nameiop==RENAME)?EJUSTRETURN:ENOENT;
    lck_mtx_unlock(&fs->lock);return error;
}
static int rd_dev_getattr(struct vnop_getattr_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;struct vnode_attr *va=ap->a_vap;
    int error=rd_dev_access(fs,ap->a_context);if(error)return error;
    lck_mtx_lock(&fs->lock);
    struct rd_dev_node *metadata=node->master?&fs->nodes[1]:node;
    VATTR_RETURN(va,va_type,node->type);VATTR_RETURN(va,va_mode,metadata->mode);
    VATTR_RETURN(va,va_uid,metadata->uid);VATTR_RETURN(va,va_gid,metadata->gid);
    VATTR_RETURN(va,va_fileid,node->ino);VATTR_RETURN(va,va_nlink,node->deleted?0:node->type==VDIR?2:1);
    VATTR_RETURN(va,va_fsid,fs->mp->mnt_vfsstat.f_fsid.val[0]);
    bool linux=!!(os_atomic_load(&vfs_context_proc(ap->a_context)->p_ladvflag,relaxed)&P_RDXNU_LINUX);
    VATTR_RETURN(va,va_rdev,linux?node->linux_dev:node->native_dev);
    VATTR_RETURN(va,va_data_size,node->type==VLNK?strlen(node->link):0);VATTR_RETURN(va,va_data_alloc,0);
    VATTR_RETURN(va,va_iosize,PAGE_SIZE);VATTR_RETURN(va,va_create_time,node->changed);
    VATTR_RETURN(va,va_modify_time,node->changed);VATTR_RETURN(va,va_access_time,node->changed);
    VATTR_RETURN(va,va_change_time,node->changed);VATTR_RETURN(va,va_flags,0);VATTR_RETURN(va,va_gen,0);VATTR_RETURN(va,va_acl,NULL);
    lck_mtx_unlock(&fs->lock);return 0;
}
static int rd_dev_setattr(struct vnop_setattr_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;struct vnode_attr *va=ap->a_vap;
    int error=rd_dev_access(fs,ap->a_context);if(error)return error;if(vfs_isrdonly(fs->mp))return EROFS;
    /* Native vnode_setattr has already checked credentials and MAC policy. */
    lck_mtx_lock(&fs->lock);
    if(node->master)node=&fs->nodes[1];
    if(VATTR_IS_ACTIVE(va,va_mode)){node->mode=va->va_mode&07777;VATTR_SET_SUPPORTED(va,va_mode);}
    if(VATTR_IS_ACTIVE(va,va_uid)){node->uid=va->va_uid;VATTR_SET_SUPPORTED(va,va_uid);}
    if(VATTR_IS_ACTIVE(va,va_gid)){node->gid=va->va_gid;VATTR_SET_SUPPORTED(va,va_gid);}
    if(VATTR_IS_ACTIVE(va,va_access_time))VATTR_SET_SUPPORTED(va,va_access_time);
    if(VATTR_IS_ACTIVE(va,va_modify_time))VATTR_SET_SUPPORTED(va,va_modify_time);
    nanotime(&node->changed);lck_mtx_unlock(&fs->lock);return VATTR_ALL_SUPPORTED(va)?0:ENOTSUP;
}
static int rd_dev_open(struct vnop_open_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);int error=rd_dev_access(node->fs,ap->a_context);if(error)return error;
    if(node->type==VCHR&&(node->fs->mp->mnt_flag&MNT_NODEV))return EACCES;
    if(node->master||node->slave)return rd_pts_open(ap);
    return node->type==VCHR?spec_open(ap):node->type==VDIR?0:ENOTSUP;
}
static int rd_dev_close(struct vnop_close_args *ap)
{struct rd_dev_node *node=vnode_fsnode(ap->a_vp);return node->master||node->slave?rd_pts_close(ap):node->type==VCHR?spec_close(ap):0;}
static int rd_dev_read(struct vnop_read_args *ap)
{return vnode_vtype(ap->a_vp)==VCHR?spec_read(ap):EISDIR;}
static int rd_dev_write(struct vnop_write_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);
    if(node->type!=VCHR)return EISDIR;
    return node->full?(uio_resid(ap->a_uio)?ENOSPC:0):spec_write(ap);
}
static int rd_dev_readlink(struct vnop_readlink_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);int error=rd_dev_access(node->fs,ap->a_context);if(error)return error;
    if(node->type!=VLNK)return EINVAL;return uiomove(node->link,(int)strlen(node->link),ap->a_uio);
}
static int rd_dev_readdir(struct vnop_readdir_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;
    int error=rd_dev_access(fs,ap->a_context);if(error)return error;
    if(!(ap->a_flags&VNODE_READDIR_EXTENDED))return ENOTSUP;
    if(node->type!=VDIR)return ENOTDIR;if(uio_offset(ap->a_uio)<0)return EINVAL;
    int count=0;uint64_t offset=uio_offset(ap->a_uio);
    if(offset<1){error=rd_rt_dirent(ap->a_uio,".",node->ino,DT_DIR,1,&count);if(error)goto done;}
    if(offset<2){error=rd_rt_dirent(ap->a_uio,"..",fs->nodes[node->parent].ino,DT_DIR,2,&count);if(error)goto done;}
    for(uint64_t i=offset>2?offset-2:1;i<fs->capacity;i++){
        char name[256];uint64_t ino=0;uint8_t type=0;
        lck_mtx_lock(&fs->lock);struct rd_dev_node *child=&fs->nodes[i];
        if(child->used&&!child->deleted&&!child->hidden&&child->parent==(unsigned)(node-fs->nodes)){
            strlcpy(name,child->name,sizeof(name));ino=child->ino;type=child->type==VDIR?DT_DIR:child->type==VCHR?DT_CHR:DT_LNK;
        }lck_mtx_unlock(&fs->lock);
        if(ino){error=rd_rt_dirent(ap->a_uio,name,ino,type,i+3,&count);if(error)goto done;}
    }if(ap->a_eofflag)*ap->a_eofflag=1;
done:if(ap->a_numdirent)*ap->a_numdirent=count;return error==ERANGE?(count?0:EINVAL):error;
}
static struct rd_dev_node *rd_dev_allocate_locked(struct rd_dev_mount *fs,unsigned parent,const char *name,size_t len,enum vtype type,mode_t mode,uid_t uid,gid_t gid)
{
    for(unsigned i=0;i<fs->capacity;i++)if(fs->nodes[i].used&&!fs->nodes[i].deleted&&!fs->nodes[i].hidden&&fs->nodes[i].parent==parent&&strlen(fs->nodes[i].name)==len&&!memcmp(fs->nodes[i].name,name,len))return NULL;
    for(unsigned i=1;i<fs->capacity;i++){
        struct rd_dev_node *node=&fs->nodes[i];if(node->used&&(!node->deleted||node->vp||node->creating||node->refs))continue;
        if(node->used&&node->master&&node->peer){struct rd_dev_node *slave=&fs->nodes[node->peer];
            if(slave->used&&(!slave->deleted||slave->vp||slave->creating||slave->refs))continue;}
        bzero(node,sizeof(*node));node->fs=fs;node->used=true;node->parent=parent;node->ino=++fs->next_ino;
        node->type=type;node->mode=mode;node->uid=uid;node->gid=gid;memcpy(node->name,name,len);node->name[len]=0;nanotime(&node->changed);return node;
    }return NULL;
}
static int rd_dev_create_node(vnode_t parent,vnode_t *out,struct componentname *cn,struct vnode_attr *va,const char *link,vfs_context_t ctx)
{
    struct rd_dev_node *dir=vnode_fsnode(parent);struct rd_dev_mount *fs=dir->fs;
    int error=rd_dev_access(fs,ctx);if(error)return error;if(vfs_isrdonly(fs->mp))return EROFS;
    if(fs->pts)return ENOTSUP;
    if(cn->cn_namelen>255)return ENAMETOOLONG;if(link&&strlen(link)>255)return ENAMETOOLONG;
    if(va->va_type!=VDIR&&va->va_type!=VLNK)return ENOTSUP;
    lck_mtx_lock(&fs->lock);
    for(unsigned i=1;i<fs->capacity;i++)if(fs->nodes[i].used&&!fs->nodes[i].deleted&&!fs->nodes[i].hidden&&fs->nodes[i].parent==(unsigned)(dir-fs->nodes)&&rd_rt_name(cn,fs->nodes[i].name)){
        lck_mtx_unlock(&fs->lock);return EEXIST;
    }
    struct rd_dev_node *node=rd_dev_allocate_locked(fs,(unsigned)(dir-fs->nodes),cn->cn_nameptr,cn->cn_namelen,va->va_type,va->va_mode&07777,va->va_uid,va->va_gid);
    if(!node)error=ENOSPC;
    else{if(link)strlcpy(node->link,link,sizeof(node->link));error=rd_dev_get_locked(node,parent,cn,out);if(error)node->deleted=true;}
    lck_mtx_unlock(&fs->lock);return error;
}
static int rd_dev_mkdir(struct vnop_mkdir_args *ap)
{return rd_dev_create_node(ap->a_dvp,ap->a_vpp,ap->a_cnp,ap->a_vap,NULL,ap->a_context);}
static int rd_dev_symlink(struct vnop_symlink_args *ap)
{return rd_dev_create_node(ap->a_dvp,ap->a_vpp,ap->a_cnp,ap->a_vap,ap->a_target,ap->a_context);}
static int rd_dev_remove_node(vnode_t parent,vnode_t vp,bool directory,vfs_context_t ctx)
{
    struct rd_dev_node *node=vnode_fsnode(vp);struct rd_dev_mount *fs=node->fs;
    int error=rd_dev_access(fs,ctx);if(error)return error;if(vfs_isrdonly(fs->mp))return EROFS;
    if(fs->pts)return EPERM;
    if(vnode_mount(parent)!=fs->mp)return EXDEV;
    if(vnode_isvroot(vp)||vnode_mountedhere(vp))return EBUSY;
    if(directory!=(node->type==VDIR))return directory?ENOTDIR:EISDIR;
    lck_mtx_lock(&fs->lock);
    if(directory)for(unsigned i=1;i<fs->capacity;i++)if(fs->nodes[i].used&&!fs->nodes[i].deleted&&!fs->nodes[i].hidden&&fs->nodes[i].parent==(unsigned)(node-fs->nodes)){error=ENOTEMPTY;break;}
    if(!error){node->deleted=true;nanotime(&node->changed);}lck_mtx_unlock(&fs->lock);
    if(!error)cache_purge(vp);return error;
}
static int rd_dev_remove(struct vnop_remove_args *ap)
{return rd_dev_remove_node(ap->a_dvp,ap->a_vp,false,ap->a_context);}
static int rd_dev_rmdir(struct vnop_rmdir_args *ap)
{return rd_dev_remove_node(ap->a_dvp,ap->a_vp,true,ap->a_context);}
static struct vnodeopv_entry_desc rd_dev_entries[]={
    {&vnop_default_desc,rd_rt_default},{&vnop_lookup_desc,(rd_rt_vop_fn)rd_dev_lookup},
    {&vnop_open_desc,(rd_rt_vop_fn)rd_dev_open},{&vnop_close_desc,(rd_rt_vop_fn)rd_dev_close},
    {&vnop_getattr_desc,(rd_rt_vop_fn)rd_dev_getattr},{&vnop_setattr_desc,(rd_rt_vop_fn)rd_dev_setattr},
    {&vnop_read_desc,(rd_rt_vop_fn)rd_dev_read},{&vnop_write_desc,(rd_rt_vop_fn)rd_dev_write},
    {&vnop_ioctl_desc,(rd_rt_vop_fn)rd_dev_ioctl},{&vnop_select_desc,(rd_rt_vop_fn)spec_select},
    {&vnop_revoke_desc,(rd_rt_vop_fn)spec_revoke},{&vnop_fsync_desc,rd_rt_nop},
    {&vnop_readdir_desc,(rd_rt_vop_fn)rd_dev_readdir},{&vnop_readlink_desc,(rd_rt_vop_fn)rd_dev_readlink},
    {&vnop_mkdir_desc,(rd_rt_vop_fn)rd_dev_mkdir},{&vnop_symlink_desc,(rd_rt_vop_fn)rd_dev_symlink},
    {&vnop_remove_desc,(rd_rt_vop_fn)rd_dev_remove},{&vnop_rmdir_desc,(rd_rt_vop_fn)rd_dev_rmdir},
    {&vnop_inactive_desc,(rd_rt_vop_fn)rd_dev_inactive},{&vnop_reclaim_desc,(rd_rt_vop_fn)rd_dev_reclaim},{NULL,NULL}};
static struct vnodeopv_desc rd_dev_opv={&rd_dev_ops,rd_dev_entries};
static struct vnodeopv_desc *rd_dev_opvs[]={&rd_dev_opv,NULL};
static void rd_dev_free(struct rd_dev_mount *fs)
{rd_linux_domain_release(fs->console_domain);lck_mtx_destroy(&fs->lock,&rd_dev_group);kfree_data(fs->nodes,fs->capacity*sizeof(*fs->nodes));kfree_type(struct rd_dev_mount,fs);}
static int rd_dev_mount_native(mount_t mp,vnode_t device,user_addr_t data,vfs_context_t ctx)
{
    (void)device;if(vfs_isupdate(mp))return 0;
    uint64_t domain=rd_linux_domain_id(vfs_context_proc(ctx));if(!domain)return EPERM;
    bool pts=!strcmp(mp->mnt_vfsstat.f_fstypename,"rddevpts");struct rd_pts_args pty={};
    struct rd_tmpfs_args args={};int error=pts?copyin(data,&pty,sizeof(pty)):copyin(data,&args,sizeof(args));if(error)return error;
    uint64_t capacity=pts?(uint64_t)pty.maximum*2+2:MIN(args.nodes,MIN(args.pages*(uint64_t)PAGE_SIZE/sizeof(struct rd_dev_node),4096ULL));
    if(pts&&(!pty.maximum||pty.maximum>1024||pty.mode>0777||pty.ptmxmode>0777))return EINVAL;
    if(!pts&&capacity<32)return ENOSPC;
    struct rd_dev_mount *fs=kalloc_type(struct rd_dev_mount,Z_WAITOK|Z_ZERO);if(!fs)return ENOMEM;
    fs->pts=pts;fs->pty=pty;fs->mp=mp;fs->domain=domain;fs->capacity=(unsigned)capacity;fs->next_ino=1;
    fs->nodes=kalloc_data(fs->capacity*sizeof(*fs->nodes),Z_WAITOK|Z_ZERO);if(!fs->nodes){kfree_type(struct rd_dev_mount,fs);return ENOMEM;}
    lck_mtx_init(&fs->lock,&rd_dev_group,LCK_ATTR_NULL);
    struct rd_dev_node *root=&fs->nodes[0];root->fs=fs;root->used=true;root->ino=1;root->type=VDIR;root->mode=0755;nanotime(&root->changed);
    static const struct {const char *name,*host,*link;enum vtype type;unsigned major,minor;mode_t mode;bool full;} defaults[]={
        {"null","/dev/null",NULL,VCHR,1,3,0666,false},{"zero","/dev/zero",NULL,VCHR,1,5,0666,false},
        {"full","/dev/zero",NULL,VCHR,1,7,0666,true},{"random","/dev/random",NULL,VCHR,1,8,0666,false},
        {"urandom","/dev/urandom",NULL,VCHR,1,9,0666,false},{"tty","/dev/tty",NULL,VCHR,5,0,0666,false},
        {"console","/dev/console",NULL,VCHR,5,1,0600,false},
        {"pts",NULL,NULL,VDIR,0,0,0755,false},{"shm",NULL,NULL,VDIR,0,0,01777,false},{"mqueue",NULL,NULL,VDIR,0,0,01777,false},
        {"fd",NULL,"/proc/self/fd",VLNK,0,0,0777,false},{"stdin",NULL,"/proc/self/fd/0",VLNK,0,0,0777,false},
        {"stdout",NULL,"/proc/self/fd/1",VLNK,0,0,0777,false},{"stderr",NULL,"/proc/self/fd/2",VLNK,0,0,0777,false},
        {"ptmx",NULL,"pts/ptmx",VLNK,0,0,0777,false}};
    for(unsigned i=0;!pts&&i<sizeof(defaults)/sizeof(defaults[0]);i++){
        dev_t dev=0;if(!strcmp(defaults[i].name,"console")&&(fs->console_domain=rd_linux_domain_console(vfs_context_proc(ctx),&dev))!=NULL){
            /* The native domain holds this open terminal for the mount's
             * lifetime through this mount's held domain reference. */
        }else if(defaults[i].host){vnode_t backing=NULLVP;
            error=rd_dev_host_lookup(defaults[i].host,&backing);if(error)break;
            if(vnode_vtype(backing)!=VCHR)error=ENXIO;else dev=vnode_specrdev(backing);vnode_put(backing);if(error)break;
        }
        struct rd_dev_node *node=rd_dev_allocate_locked(fs,0,defaults[i].name,strlen(defaults[i].name),defaults[i].type,defaults[i].mode,0,0);
        if(!node){error=ENOSPC;break;}node->native_dev=dev;node->linux_dev=makedev(defaults[i].major,defaults[i].minor);node->full=defaults[i].full;
        if(defaults[i].link)strlcpy(node->link,defaults[i].link,sizeof(node->link));
    }
    if(pts){struct rd_dev_node *ptmx=rd_dev_allocate_locked(fs,0,"ptmx",4,VCHR,pty.ptmxmode,0,0);
        if(!ptmx)error=ENOSPC;else ptmx->linux_dev=makedev(5,2);}
    if(error){rd_dev_free(fs);return error;}
    vnode_t vp=NULLVP;lck_mtx_lock(&fs->lock);error=rd_dev_get_locked(root,NULLVP,NULL,&vp);lck_mtx_unlock(&fs->lock);
    if(!error){error=vnode_ref(vp);if(error)vnode_recycle(vp);else fs->root=vp;vnode_put(vp);}
    if(error){rd_dev_free(fs);return error;}
    vfs_setfsprivate(mp,fs);vfs_getnewfsid(mp);strlcpy(mp->mnt_vfsstat.f_mntfromname,pts?"devpts":"devtmpfs",sizeof(mp->mnt_vfsstat.f_mntfromname));return 0;
}
static int rd_dev_root(mount_t mp,vnode_t *out,vfs_context_t ctx)
{(void)ctx;struct rd_dev_mount *fs=vfs_fsprivate(mp);int error=vnode_getwithref(fs->root);if(!error)*out=fs->root;return error;}
static int rd_dev_unmount(mount_t mp,int flags,vfs_context_t ctx)
{
    (void)ctx;struct rd_dev_mount *fs=vfs_fsprivate(mp);int error=vnode_getwithref(fs->root);if(error)return error;
    error=vflush(mp,fs->root,(flags&MNT_FORCE)?FORCECLOSE:0);
    if(!error&&!(flags&MNT_FORCE)&&vnode_isinuse(fs->root,1))error=EBUSY;
    if(error){vnode_put(fs->root);return error;}vnode_t root=fs->root;vnode_rele(root);vnode_recycle(root);vnode_put(root);
    vfs_setfsprivate(mp,NULL);rd_dev_free(fs);return 0;
}
static int rd_dev_statfs(mount_t mp,struct vfs_attr *va,vfs_context_t ctx)
{
    (void)ctx;struct rd_dev_mount *fs=vfs_fsprivate(mp);unsigned used=0;lck_mtx_lock(&fs->lock);
    for(unsigned i=0;i<fs->capacity;i++)if(fs->nodes[i].used&&(!fs->nodes[i].deleted||fs->nodes[i].vp||fs->nodes[i].refs||fs->nodes[i].creating))used++;
    lck_mtx_unlock(&fs->lock);VFSATTR_RETURN(va,f_bsize,PAGE_SIZE);VFSATTR_RETURN(va,f_iosize,PAGE_SIZE);
    VFSATTR_RETURN(va,f_blocks,(fs->capacity*sizeof(*fs->nodes)+PAGE_SIZE-1)/PAGE_SIZE);
    VFSATTR_RETURN(va,f_bfree,(fs->capacity-used)*sizeof(*fs->nodes)/PAGE_SIZE);VFSATTR_RETURN(va,f_bavail,va->f_bfree);
    VFSATTR_RETURN(va,f_files,fs->capacity);VFSATTR_RETURN(va,f_ffree,fs->capacity-used);VFSATTR_RETURN(va,f_fsid,mp->mnt_vfsstat.f_fsid);return 0;
}
static struct vfsops rd_dev_vfs_ops={.vfs_mount=rd_dev_mount_native,.vfs_root=rd_dev_root,.vfs_unmount=rd_dev_unmount,.vfs_getattr=rd_dev_statfs,.vfs_sync=rd_rt_sync};
static vfstable_t rd_dev_table[2];
static int rd_dev_register(bool pts)
{
    lck_mtx_lock(&rd_rt_register_lock);int error=0;
    if(!rd_dev_table[pts]){struct vfs_fsentry entry={.vfe_vfsops=&rd_dev_vfs_ops,.vfe_vopcnt=1,.vfe_opvdescs=rd_dev_opvs,
        .vfe_flags=VFS_TBLTHREADSAFE|VFS_TBLNOTYPENUM|VFS_TBL64BITREADY|VFS_TBLREADDIR_EXTENDED};
        strlcpy(entry.vfe_fsname,pts?"rddevpts":"rddevfs",sizeof(entry.vfe_fsname));error=vfs_fsadd(&entry,&rd_dev_table[pts]);}
    lck_mtx_unlock(&rd_rt_register_lock);return error;
}
