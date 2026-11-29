/* Ownership metadata for actual native mounts. No permanent mount/vnode
 * references: native iteration/busy locks protect each reporting operation. */
static LCK_GRP_DECLARE(rd_mount_group,"rd_linux_mounts");
static LCK_MTX_DECLARE(rd_mount_lock,&rd_mount_group);
/* Serialize guest topology mutations, never ordinary filesystem I/O. Native
 * mount/vnode locks still protect publication against native callers. */
static LCK_MTX_DECLARE(rd_mount_commands,&rd_mount_group);
void rd_linux_mount_command_begin(void){lck_mtx_lock(&rd_mount_commands);}
void rd_linux_mount_command_end(void){lck_mtx_unlock(&rd_mount_commands);}
static void rd_mountinfo_notify(uint64_t);
struct rd_mount_owner {struct rd_mount_owner *next;mount_t mp;uint64_t domain;struct rd_linux_domain *owner;bool unpublished,visible;};
static struct rd_mount_owner *rd_mount_owners;
static uint64_t rd_owned_mounts_live;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_owned_mounts_live,CTLFLAG_RD,&rd_owned_mounts_live,"Owned native Linux mount records");
static void rd_mount_published(mount_t mp)
{
    uint64_t domain=0;lck_mtx_lock(&rd_mount_lock);
    for(struct rd_mount_owner *item=rd_mount_owners;item;item=item->next)
        if(item->mp==mp&&!item->unpublished){item->visible=true;domain=item->domain;break;}
    lck_mtx_unlock(&rd_mount_lock);if(domain)rd_mountinfo_notify(domain);
}
static void rd_mount_hidden(mount_t mp)
{
    uint64_t domain=0;lck_mtx_lock(&rd_mount_lock);
    for(struct rd_mount_owner *item=rd_mount_owners;item;item=item->next)
        if(item->mp==mp&&item->visible){item->visible=false;domain=item->domain;break;}
    lck_mtx_unlock(&rd_mount_lock);if(domain)rd_mountinfo_notify(domain);
}
static void rd_mount_set_unpublished(mount_t mp,bool value)
{
    lck_mtx_lock(&rd_mount_lock);
    for(struct rd_mount_owner *item=rd_mount_owners;item;item=item->next)
        if(item->mp==mp){item->unpublished=value;break;}
    lck_mtx_unlock(&rd_mount_lock);
}
bool rd_linux_mntview_contains(proc_t,mount_t);
static bool rd_linux_mount_unpublished(mount_t mp)
{
    bool detached=false;
    lck_mtx_lock(&rd_mount_lock);
    for(struct rd_mount_owner *item=rd_mount_owners;item;item=item->next)
        if(item->mp==mp){detached=item->unpublished;break;}
    lck_mtx_unlock(&rd_mount_lock);return detached;
}
bool rd_linux_mount_detached(proc_t p,mount_t mp)
{
    return rd_linux_mount_unpublished(mp)&&!rd_linux_mntview_contains(p,mp);
}
static uint64_t rd_mount_owner(mount_t mp)
{
    uint64_t domain=0;lck_mtx_lock(&rd_mount_lock);
    for(struct rd_mount_owner *item=rd_mount_owners;item;item=item->next)
        if(item->mp==mp){domain=item->domain;break;}
    lck_mtx_unlock(&rd_mount_lock);return domain;
}
static int rd_mount_track(mount_t mp,vfs_context_t ctx)
{
    proc_t p=vfs_context_proc(ctx);
    if(!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return 0;
    uint64_t domain=rd_linux_domain_id(p);if(!domain)return EPERM;
    struct rd_mount_owner *item=kalloc_type(struct rd_mount_owner,Z_WAITOK|Z_ZERO);
    if(!item)return ENOMEM;item->mp=mp;item->domain=domain;item->owner=rd_linux_domain_hold(p);
    if(!item->owner){kfree_type(struct rd_mount_owner,item);return EPERM;}
    lck_mtx_lock(&rd_mount_lock);item->next=rd_mount_owners;rd_mount_owners=item;lck_mtx_unlock(&rd_mount_lock);
    os_atomic_inc(&rd_owned_mounts_live,relaxed);
    return 0;
}
static void rd_mount_forget(mount_t mp)
{
    struct rd_mount_owner *old=NULL;lck_mtx_lock(&rd_mount_lock);
    for(struct rd_mount_owner **slot=&rd_mount_owners;*slot;slot=&(*slot)->next)
        if((*slot)->mp==mp){old=*slot;*slot=old->next;break;}
    lck_mtx_unlock(&rd_mount_lock);if(old){
        if(old->visible)rd_mountinfo_notify(old->domain);
        rd_linux_domain_release(old->owner);kfree_type(struct rd_mount_owner,old);
        os_atomic_dec(&rd_owned_mounts_live,relaxed);
    }
}
struct rd_mount_report {vfs_context_t ctx;proc_t target;uint64_t domain;uio_t uio;off_t skip;bool info;int error;char *path,*escaped,*source_root,*line;const void *entries;};
int rd_build_path_in_mount_view(vnode_t,char *,int,int *,vfs_context_t,const void *,vnode_t);
int rd_linux_mount_build_path(proc_t,vnode_t,char *,int,int *,vfs_context_t,vnode_t);
vnode_t rd_mntview_path_parent(const void *,mount_t);
uint32_t rd_mntview_path_restrictions(const void *,mount_t);
uint64_t rd_mntview_path_peer_group(const void *,mount_t);
static int rd_mntview_report(struct rd_mntns *,struct rd_mount_report *);
static int rd_mount_escape(const char *source,char *out,size_t capacity)
{
    size_t used=0;
    for(;*source;source++){
        unsigned char c=*source;
        bool escape=c==' '||c=='\t'||c=='\n'||c=='\\';
        if(used+(escape?4:1)>=capacity)return ENAMETOOLONG;
        if(escape){out[used++]='\\';out[used++]='0'+((c>>6)&7);out[used++]='0'+((c>>3)&7);out[used++]='0'+(c&7);}
        else out[used++]=c;
    }
    out[used]=0;return 0;
}
static dev_t rd_bind_device(mount_t);
static int rd_bind_source_path(mount_t,char *,int,vfs_context_t);
static mount_t rd_bind_backing_mount(mount_t);
static mount_t rd_bind_storage_mount(mount_t);
static int rd_mount_report_one(mount_t mp,void *argument)
{
    struct rd_mount_report *r=argument;proc_t p=vfs_context_proc(r->ctx);
    bool owned=rd_mount_owner(mp)==r->domain;
    /* A native volume mounted exactly at the domain root is also visible.
     * An enclosing native mount whose root lies outside chroot is omitted,
     * matching Linux's mountinfo path filtering rather than inventing a bind. */
    if(!owned&&(!p->p_fd.fd_rdir||vnode_mount(p->p_fd.fd_rdir)!=mp))return VFS_RETURNED;
    if(vfs_busy(mp,LK_NOWAIT))return VFS_RETURNED;
    vnode_t root=NULLVP;int error=VFS_ROOT(mp,&root,r->ctx);
    if(error){r->error=error;goto done;}
    int length=MAXPATHLEN;
    error=rd_build_path_in_mount_view(root,r->path,MAXPATHLEN,&length,r->ctx,r->entries,NULLVP);
    vnode_put(root);
    if(error==ENOENT){error=0;goto done;}
    if(error){r->error=error;goto done;}
    error=rd_mount_escape(r->path,r->escaped,MAXPATHLEN*4);
    if(error){r->error=error;goto done;}
    uint32_t flags=mp->mnt_flag|rd_mntview_path_restrictions(r->entries,mp);
    char options[96];
    snprintf(options,sizeof(options),"%s%s%s%s%s%s",flags&MNT_RDONLY?"ro":"rw",
        flags&MNT_NOSUID?",nosuid":"",flags&MNT_NODEV?",nodev":"",
        flags&MNT_NOEXEC?",noexec":"",flags&MNT_NOATIME?",noatime":"",
        flags&MNT_STRICTATIME?",strictatime":"");
    const char *type=mp->mnt_vfsstat.f_fstypename;
    bool bind=!strcmp(type,"rdbindfs");
    if(bind)type=rd_bind_storage_mount(mp)->mnt_vfsstat.f_fstypename;
    const char *source_root="/";
    if(bind&&r->info){
        error=rd_bind_source_path(mp,r->path,MAXPATHLEN,r->ctx);
        if(!error)error=rd_mount_escape(r->path,r->source_root,MAXPATHLEN*4);
        if(error){r->error=error;goto done;}
        source_root=r->source_root;
    }
    if(!strcmp(type,"rdprocfs"))type="proc";else if(!strcmp(type,"rdsysfs"))type="sysfs";else if(!strcmp(type,"rddevfs"))type="devtmpfs";else if(!strcmp(type,"rddevpts"))type="devpts";else if(!strcmp(type,"rdcgroup"))type="cgroup2";
    uint64_t id=vfs_mount_id(mp)+1,parent=id;
    vnode_t covered=rd_mntview_path_parent(r->entries,mp);
    if(covered)parent=vfs_mount_id(vnode_mount(covered))+1;
    dev_t device=bind?rd_bind_device(mp):mp->mnt_vfsstat.f_fsid.val[0];
    bool super_readonly=vfs_isrdonly(bind?rd_bind_storage_mount(mp):mp);
    int bytes;
    char propagation[40]={};
    uint64_t group=rd_mntview_path_peer_group(r->entries,mp);
    if(group)snprintf(propagation,sizeof(propagation)," shared:%llu",group);
    if(r->info)bytes=snprintf(r->line,MAXPATHLEN*8+512,"%llu %llu %u:%u %s %s %s%s - %s %s %s\n",
        id,parent,(unsigned)major(device),(unsigned)minor(device),source_root,r->escaped,options,propagation,type,type,super_readonly?"ro":"rw");
    else bytes=snprintf(r->line,MAXPATHLEN*8+512,"%s %s %s %s 0 0\n",type,r->escaped,type,options);
    if(bytes<0||bytes>=MAXPATHLEN*8+512){r->error=EOVERFLOW;goto done;}
    if(r->skip>=bytes){r->skip-=bytes;goto done;}
    size_t amount=MIN((size_t)(bytes-r->skip),(size_t)uio_resid(r->uio));
    r->error=uiomove(r->line+r->skip,(int)amount,r->uio);r->skip=0;
done:
    vfs_unbusy(mp);return r->error||!uio_resid(r->uio)?VFS_RETURNED_DONE:VFS_RETURNED;
}
static int rd_mount_report_read(uio_t uio,vfs_context_t ctx,proc_t target,bool info)
{
    if(uio_offset(uio)<0)return EINVAL;
    char *storage=kalloc_data(MAXPATHLEN*17+512,Z_WAITOK|Z_ZERO);if(!storage)return ENOMEM;
    struct rd_mount_report r={.ctx=ctx,.target=target,.domain=rd_linux_domain_id(target),
        .uio=uio,.skip=uio_offset(uio),.info=info,.path=storage,
        .escaped=storage+MAXPATHLEN,.source_root=storage+MAXPATHLEN*5,.line=storage+MAXPATHLEN*9};
    struct rd_mntns *ns=rd_linux_mntns_hold(target);
    int error=ns?rd_mntview_report(ns,&r):vfs_iterate(0,rd_mount_report_one,&r);
    rd_linux_mntns_release(ns);
    kfree_data(storage,MAXPATHLEN*17+512);return error?error:r.error;
}
