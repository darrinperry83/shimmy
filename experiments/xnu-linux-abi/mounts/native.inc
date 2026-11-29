#include <sys/sysctl.h>
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_mount_trace,CTLFLAG_RD,&rd_mount_trace,"Last diagnostic mount step/errno");
/* Mount operations remain in XNU's VFS: native credentials, MAC hooks,
 * vnode references, mount publication, page cache, quotas and unmount checks.
 * The Apple tmpfs driver consumes a user-space argument structure. Marshal it
 * into a short-lived anonymous map, never into the application's stack.
 */
uint64_t rd_linux_domain_id(struct proc *);
int rd_linux_mount_authorize(proc_t);
bool rd_linux_has_mount_view(proc_t);
bool rd_linux_cap_admin(proc_t);
static int rd_rt_register(bool);
static int rd_dev_register(bool);
int rd_linux_mount_runtime(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags,bool sysfs)
{
    int error=rd_linux_mount_authorize(p);if(error)return error;
    if(flags&~(1ULL|2|4|8|1024|0x1000000))return ENOTSUP;
    if((flags&1024)&&(flags&0x1000000))return EINVAL;
    char options[256]={};size_t copied=0;
    if(data&&(error=copyinstr(data,options,sizeof(options),&copied)))return error;
    if(*options)return EINVAL;
    error=rd_rt_register(sysfs);if(error)return error;
    int native=0;if(flags&1)native|=MNT_RDONLY;if(flags&2)native|=MNT_NOSUID;
    if(flags&4)native|=MNT_NODEV;if(flags&8)native|=MNT_NOEXEC;
    if(flags&1024)native|=MNT_NOATIME;if(flags&0x1000000)native|=MNT_STRICTATIME;
    vfs_context_t ctx=vfs_context_current();struct nameidata nd;
    NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|WANTPARENT|AUDITVNPATH1,UIO_USERSPACE64,path,ctx);
    error=namei(&nd);if(error)return error;
    error=mount_common(sysfs?"rdsysfs":"rdprocfs",nd.ni_dvp,nd.ni_vp,&nd.ni_cnd,USER_ADDR_NULL,native,0,NULL,ctx,NULL);
    vnode_put(nd.ni_vp);vnode_put(nd.ni_dvp);nameidone(&nd);return error;
}
struct rd_pts_args {uint32_t maximum,gid,mode,ptmxmode;};
struct rd_tmpfs_args { uint64_t pages,nodes,options; };
static int rd_tmpfs_number(const char *s,uint64_t *out,int base,bool units)
{
    uint64_t n=0;bool digit=false;
    while(*s>='0'&&*s<'0'+base){unsigned d=*s++-'0';if(n>(UINT64_MAX-d)/base)return EINVAL;n=n*base+d;digit=true;}
    if(!digit)return EINVAL;
    unsigned shift=0;
    if(*s=='k'||*s=='K')shift=10;
    else if(*s=='m'||*s=='M')shift=20;
    else if(*s=='g'||*s=='G')shift=30;
    if(shift&&!units)return EINVAL;
    if(shift){s++;if(n>(UINT64_MAX>>shift))return EINVAL;n<<=shift;}
    if(*s)return EINVAL;*out=n;return 0;
}
static int rd_tmpfs_options(user_addr_t data,struct rd_tmpfs_args *args,struct vnode_attr *root,mode_t default_mode)
{
    extern uint64_t max_mem;
    uint64_t bytes=max_mem/2;args->nodes=(max_mem/PAGE_SIZE)/2;args->options=0; /* case-sensitive (-e) */
    VATTR_INIT(root);VATTR_SET(root,va_mode,default_mode);
    VATTR_SET(root,va_uid,kauth_cred_getuid(vfs_context_ucred(vfs_context_current())));
    VATTR_SET(root,va_gid,kauth_cred_getgid(vfs_context_ucred(vfs_context_current())));
    char options[1024]={};size_t copied=0;int error=0;
    if(data&&(error=copyinstr(data,options,sizeof(options),&copied)))return error;
    for(char *item=options;*item;){
        char *next=strchr(item,',');if(next)*next++=0;
        char *eq=strchr(item,'=');if(!eq)return EINVAL;*eq++=0;
        bool sized=!strcmp(item,"size")||!strcmp(item,"nr_inodes");
        size_t len=strlen(eq);bool percent=!strcmp(item,"size")&&len&&eq[len-1]=='%';
        if(percent)eq[len-1]=0;
        uint64_t n=0;error=rd_tmpfs_number(eq,&n,!strcmp(item,"mode")?8:10,sized&&!percent);
        if(!error&&percent){if(n>100)return ENOTSUP;n=(max_mem/100)*n+(max_mem%100)*n/100;}
        if(error)return error;
        if(!strcmp(item,"size")){if(!n)return ENOTSUP;bytes=n;}
        else if(!strcmp(item,"nr_inodes")){if(!n)return ENOTSUP;args->nodes=n;}
        else if(!strcmp(item,"mode")){if(n>07777)return EINVAL;VATTR_SET(root,va_mode,n);}
        else if(!strcmp(item,"uid")){if(n>=UINT32_MAX)return EINVAL;VATTR_SET(root,va_uid,n);}
        else if(!strcmp(item,"gid")){if(n>=UINT32_MAX)return EINVAL;VATTR_SET(root,va_gid,n);}
        else return EINVAL;
        if(!next)break;item=next;if(!*item)break;
    }
    if(bytes>UINT64_MAX-(PAGE_SIZE-1))return EINVAL;
    args->pages=(bytes+PAGE_SIZE-1)/PAGE_SIZE;
    return 0;
}
int rd_linux_mount_authorize(proc_t p)
{
    int error=suser(vfs_context_ucred(vfs_context_current()),NULL);
    if(error)return error;
    if(rd_linux_has_mount_view(p)&&!rd_linux_cap_admin(p))return EPERM;
    return rd_linux_domain_id(p)&&p->p_fd.fd_rdir?0:EPERM;
}
int
rd_linux_chroot(proc_t p, user_addr_t path)
{
    int error = rd_linux_mount_authorize(p);
    if (error)
        return error;
    proc_dirs_lock_shared(p);
    vnode_t root = p->p_fd.fd_rdir;
    error = root ? vnode_getwithref(root) : EPERM;
    proc_dirs_unlock_shared(p);
    if (error)
        return error;
    rd_linux_mount_command_begin();
    error = rd_chroot(p, path, root);
    rd_linux_mount_command_end();
    vnode_put(root);
    return error;
}

static int rd_linux_mount_memory(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags,bool devices)
{
    rd_mount_step(1,0);vfs_context_t ctx=vfs_context_current();int error=suser(vfs_context_ucred(ctx),NULL);
    if(error)return error;
    /* No mount namespace exists yet: require an owned, chrooted Linux domain.
     * Never turn a failed/new unsupported operation into an acknowledged mount. */
    if(!rd_linux_domain_id(p)||!p->p_fd.fd_rdir)return EPERM;
    const uint64_t supported=1|2|4|8|1024|0x1000000;
    if(flags&~supported)return ENOTSUP;
    if((flags&1024)&&(flags&0x1000000))return EINVAL;
    struct rd_tmpfs_args args={};struct vnode_attr root;
    error=rd_tmpfs_options(data,&args,&root,devices?0755:01777);rd_mount_step(2,error);if(error)return error;
    if(devices&&(error=rd_dev_register(false)))return error;
    int native=0;if(flags&1)native|=MNT_RDONLY;if(flags&2)native|=MNT_NOSUID;
    if(flags&4)native|=MNT_NODEV;if(flags&8)native|=MNT_NOEXEC;
    if(flags&1024)native|=MNT_NOATIME;if(flags&0x1000000)native|=MNT_STRICTATIME;
    struct mmap_args map={.len=PAGE_SIZE,.prot=PROT_READ|PROT_WRITE,.flags=MAP_PRIVATE|MAP_ANON,.fd=-1};
    user_addr_t scratch=0;rd_mount_step(3,0);error=mmap(p,&map,&scratch);rd_mount_step(4,error);if(error)return error;
    error=copyout(&args,scratch,sizeof(args));rd_mount_step(5,error);
    if(!error){
        struct nameidata nd;NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|WANTPARENT|AUDITVNPATH1,UIO_USERSPACE64,path,ctx);
        rd_mount_step(6,0);error=namei(&nd);rd_mount_step(7,error);
        if(!error){
            rd_mount_step(8,0);error=mount_common(devices?"rddevfs":"tmpfs",nd.ni_dvp,nd.ni_vp,&nd.ni_cnd,scratch,native,0,NULL,ctx,&root);rd_mount_step(15,error);
            vnode_put(nd.ni_vp);vnode_put(nd.ni_dvp);nameidone(&nd);
        }
    }
    struct munmap_args unmap={.addr=scratch,.len=PAGE_SIZE};int32_t result;
    (void)munmap(p,&unmap,&result);return error;
}
int rd_linux_mount_tmpfs(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags)
{return rd_linux_mount_memory(p,path,data,flags,false);}
int rd_linux_mount_devices(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags)
{return rd_linux_mount_memory(p,path,data,flags,true);}
static const struct rd_pts_args rd_pts_defaults={256,UINT32_MAX,0600,0000};
static int
rd_pts_option(struct rd_pts_args *args, const char *key, const char *value)
{
    if(!strcmp(key,"newinstance"))return value?EINVAL:0;
    if(!value)return EINVAL;
    uint64_t n;
    int error=rd_tmpfs_number(value,&n,(!strcmp(key,"mode")||!strcmp(key,"ptmxmode"))?8:10,false);
    if(error)return error;
    if(!strcmp(key,"gid")){if(n>=UINT32_MAX)return EINVAL;args->gid=(uint32_t)n;}
    else if(!strcmp(key,"mode")){if(n>0777)return EINVAL;args->mode=(uint32_t)n;}
    else if(!strcmp(key,"ptmxmode")){if(n>0777)return EINVAL;args->ptmxmode=(uint32_t)n;}
    else if(!strcmp(key,"max")){if(!n||n>1024)return ENOTSUP;args->maximum=(uint32_t)n;}
    else return EINVAL;
    return 0;
}
int rd_linux_mount_pts(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags)
{
    int error=rd_linux_mount_authorize(p);if(error)return error;
    if(flags&~(1ULL|2|4|8|1024|0x1000000))return ENOTSUP;
    if((flags&1024)&&(flags&0x1000000))return EINVAL;
    struct rd_pts_args args=rd_pts_defaults;char options[512]={};size_t copied=0;
    if(data&&(error=copyinstr(data,options,sizeof(options),&copied)))return error;
    for(char *item=options;*item;){char *next=strchr(item,',');if(next)*next++=0;
        char *value=strchr(item,'=');if(value)*value++=0;
        error=rd_pts_option(&args,item,value);if(error)return error;
        if(!next)break;item=next;
    }
    error=rd_dev_register(true);if(error)return error;
    int native=0;if(flags&1)native|=MNT_RDONLY;if(flags&2)native|=MNT_NOSUID;
    if(flags&4)native|=MNT_NODEV;if(flags&8)native|=MNT_NOEXEC;
    if(flags&1024)native|=MNT_NOATIME;if(flags&0x1000000)native|=MNT_STRICTATIME;
    struct mmap_args map={.len=PAGE_SIZE,.prot=PROT_READ|PROT_WRITE,.flags=MAP_PRIVATE|MAP_ANON,.fd=-1};user_addr_t scratch=0;
    error=mmap(p,&map,&scratch);if(error)return error;error=copyout(&args,scratch,sizeof(args));
    if(!error){vfs_context_t ctx=vfs_context_current();struct nameidata nd;
        NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|WANTPARENT|AUDITVNPATH1,UIO_USERSPACE64,path,ctx);error=namei(&nd);
        if(!error){error=mount_common("rddevpts",nd.ni_dvp,nd.ni_vp,&nd.ni_cnd,scratch,native,0,NULL,ctx,NULL);
            vnode_put(nd.ni_vp);vnode_put(nd.ni_dvp);nameidone(&nd);}}
    struct munmap_args unmap={.addr=scratch,.len=PAGE_SIZE};int32_t result;(void)munmap(p,&unmap,&result);return error;
}
static int rd_linux_detach_leaf(proc_t,mount_t);
static int rd_mntview_detach(proc_t,mount_t);
int rd_linux_unmount_tmpfs(proc_t p,user_addr_t path,uint64_t flags)
{
    vfs_context_t ctx=vfs_context_current();int error=suser(vfs_context_ucred(ctx),NULL);
    if(error)return error;
    if(!rd_linux_domain_id(p)||!p->p_fd.fd_rdir)return EPERM;
    if(flags&~10ULL)return ENOTSUP; /* Force/expire need separate Linux semantics. */
    struct nameidata nd;NDINIT(&nd,LOOKUP,OP_UNMOUNT,FOLLOW|AUDITVNPATH1,UIO_USERSPACE64,path,ctx);
    if(flags&8)nd.ni_flag|=NAMEI_NOFOLLOW_ANY;
    error=namei(&nd);if(error)return error;
    vnode_t vp=nd.ni_vp;mount_t mp=vnode_mount(vp);nameidone(&nd);
    if(!vnode_isvroot(vp))error=EINVAL;
    else if(rd_mount_owner(mp)!=rd_linux_domain_id(p))error=EPERM;
#if CONFIG_MACF
    else error=mac_mount_check_umount(ctx,mp);
#endif
    if(error){vnode_put(vp);return error;}
    if(rd_linux_has_mount_view(p)){
        if(!rd_linux_cap_admin(p))error=EPERM;
        else error=flags&2?rd_mntview_detach(p,mp):ENOTSUP;
        vnode_put(vp);
        return error;
    }
    if(flags&2){error=rd_linux_detach_leaf(p,mp);vnode_put(vp);return error;}
    mount_ref(mp,0);vnode_put(vp);return safedounmount(mp,0,ctx);
}
static int rd_mntview_remount(proc_t,vnode_t,uint64_t);
int rd_linux_remount(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags)
{
    int error=rd_linux_mount_authorize(p);if(error)return error;
    if(!(flags&32)||(flags&~(32ULL|1|2|4|8|1024|4096|0x1000000)))return ENOTSUP;
    if((flags&1024)&&(flags&0x1000000))return EINVAL;
    char options[256]={};size_t length=0;
    if(data&&(error=copyinstr(data,options,sizeof(options),&length)))return error;
    if(*options)return ENOTSUP; /* Never silently ignore changed quotas/options. */
    vfs_context_t ctx=vfs_context_current();struct nameidata nd;
    NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|WANTPARENT|AUDITVNPATH1,UIO_USERSPACE64,path,ctx);
    error=namei(&nd);if(error)return error;
    mount_t mp=vnode_mount(nd.ni_vp);
    if(rd_linux_has_mount_view(p))error=rd_mntview_remount(p,nd.ni_vp,flags);
    else if(!vnode_isvroot(nd.ni_vp))error=EINVAL;
    else if(rd_mount_owner(mp)!=rd_linux_domain_id(p))error=EPERM;
    else if(((flags&4096)!=0)!=(!strcmp(mp->mnt_vfsstat.f_fstypename,"rdbindfs")))error=EINVAL;
    else{
        int native=MNT_UPDATE;if(flags&1)native|=MNT_RDONLY;if(flags&2)native|=MNT_NOSUID;
        if(flags&4)native|=MNT_NODEV;if(flags&8)native|=MNT_NOEXEC;
        if(flags&1024)native|=MNT_NOATIME;if(flags&0x1000000)native|=MNT_STRICTATIME;
        char type[MFSNAMELEN];strlcpy(type,mp->mnt_vfsstat.f_fstypename,sizeof(type));
        error=mount_common(type,nd.ni_dvp,nd.ni_vp,&nd.ni_cnd,USER_ADDR_NULL,native,0,NULL,ctx,NULL);
    }
    vnode_put(nd.ni_vp);vnode_put(nd.ni_dvp);nameidone(&nd);return error;
}

/* Resolve the actual native cwd against the owned process root. No host-path
 * prefix subtraction or userspace cwd table participates in getcwd. */
int rd_linux_getcwd(proc_t p,user_addr_t destination,uint64_t capacity,user_ssize_t *result)
{
    if(!capacity)return ERANGE;
    proc_dirs_lock_shared(p);vnode_t cwd=p->p_fd.fd_cdir;uint32_t vid=cwd?vnode_vid(cwd):0;if(cwd)vnode_hold(cwd);proc_dirs_unlock_shared(p);
    if(!cwd)return ENOENT;int error=vnode_getwithvid(cwd,vid);vnode_drop(cwd);if(error)return error;
    if(rd_linux_mount_detached(p,vnode_mount(cwd))){vnode_put(cwd);return ENOENT;}
    char *text=kalloc_data(MAXPATHLEN,Z_WAITOK);if(!text){vnode_put(cwd);return ENOMEM;}
    int length=MAXPATHLEN;error=rd_linux_mount_build_path(p,cwd,text,MAXPATHLEN,&length,vfs_context_current(),NULLVP);vnode_put(cwd);
    if(!error){size_t bytes=strlen(text)+1;if(bytes>capacity)error=ERANGE;else{error=copyout(text,destination,bytes);if(!error)*result=(user_ssize_t)bytes;}}
    kfree_data(text,MAXPATHLEN);return error;
}
