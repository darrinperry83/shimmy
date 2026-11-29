/* Per-domain Linux mount views. An attachment pins its native root and
 * covered vnode. The global mount cache never publishes private attachments. */
struct rd_fscontext;
bool rd_linux_cap_admin(proc_t);
static void rd_fs_retain(struct rd_fscontext *);
static void rd_fs_release(void *);

struct rd_mntentry {
    struct rd_mntentry *next;
    mount_t mount;
    vnode_t root,covered;
    struct rd_fscontext *owner;
};
struct rd_mntview {
    struct rd_mntns base;
    lck_mtx_t lock;
    struct rd_mntentry *entries;
};
static uint64_t rd_mntviews_live;
static int rd_mntviews_enabled;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_mount_namespaces_live,CTLFLAG_RD,
    &rd_mntviews_live,"Live private Linux mount views");
SYSCTL_INT(_kern,OID_AUTO,rdxnu_linux_mount_namespaces,CTLFLAG_RW,
    &rd_mntviews_enabled,0,"Enable experimental Linux private mount views");

static void
rd_mntentry_release(struct rd_mntentry *entry)
{
    vnode_rele(entry->root);
    vnode_rele(entry->covered);
    if(entry->owner)rd_fs_release(entry->owner);
    kfree_type(struct rd_mntentry,entry);
}
static void
rd_mntview_destroy(struct rd_mntns *base)
{
    struct rd_mntview *view=(struct rd_mntview *)base;
    while(view->entries){
        struct rd_mntentry *entry=view->entries;
        view->entries=entry->next;
        rd_mntentry_release(entry);
    }
    lck_mtx_destroy(&view->lock,&rd_mount_group);
    kfree_type(struct rd_mntview,view);
    os_atomic_dec(&rd_mntviews_live,relaxed);
}
static int
rd_mntentry_add(struct rd_mntentry **head,mount_t mp,vnode_t root,vnode_t covered,
    struct rd_fscontext *owner)
{
    struct rd_mntentry *entry=kalloc_type(struct rd_mntentry,Z_WAITOK|Z_ZERO);
    if(!entry)return ENOMEM;
    int error=vnode_ref(root);
    if(!error){
        error=vnode_ref(covered);
        if(error)vnode_rele(root);
    }
    if(error){kfree_type(struct rd_mntentry,entry);return error;}
    if(owner)rd_fs_retain(owner);
    entry->mount=mp;entry->root=root;entry->covered=covered;entry->owner=owner;
    entry->next=*head;*head=entry;
    return 0;
}
struct rd_mnt_snapshot {
    struct rd_mntview *view;
    vfs_context_t ctx;
    uint64_t domain;
    int error;
};
static int
rd_mnt_snapshot_one(mount_t mp,void *argument)
{
    struct rd_mnt_snapshot *snapshot=argument;
    if(rd_mount_owner(mp)!=snapshot->domain)return VFS_RETURNED;
    if(vfs_busy(mp,LK_NOWAIT)){
        snapshot->error=EBUSY;
        return VFS_RETURNED_DONE;
    }
    vnode_t covered=mp->mnt_vnodecovered,root=NULLVP;
    int error=covered?vnode_getwithref(covered):ENOENT;
    if(!error){
        error=VFS_ROOT(mp,&root,snapshot->ctx);
        if(!error){
            error=rd_mntentry_add(&snapshot->view->entries,mp,root,covered,NULL);
            vnode_put(root);
        }
        vnode_put(covered);
    }
    vfs_unbusy(mp);
    snapshot->error=error;
    return error?VFS_RETURNED_DONE:VFS_RETURNED;
}
int
rd_linux_unshare_mounts(proc_t p)
{
    if(!os_atomic_load(&rd_mntviews_enabled,relaxed))return ENOTSUP;
    int error=rd_linux_mount_authorize(p);
    if(error)return error;
    if(!rd_linux_cap_admin(p))return EPERM;
    if(rd_rt_threads(p)!=1)return ENOTSUP;

    struct rd_mntview *fresh=kalloc_type(struct rd_mntview,Z_WAITOK|Z_ZERO);
    if(!fresh)return ENOMEM;
    os_ref_init(&fresh->base.refs,NULL);
    fresh->base.destroy=rd_mntview_destroy;
    lck_mtx_init(&fresh->lock,&rd_mount_group,LCK_ATTR_NULL);
    os_atomic_inc(&rd_mntviews_live,relaxed);
    struct rd_mntview *old=(struct rd_mntview *)rd_linux_mntns_hold(p);
    rd_linux_mount_command_begin();
    if(old){
        /* Preserve the stacking order when taking another snapshot. Mount
         * commands serialize the source list while native refs are acquired. */
        struct rd_mntentry *reverse=NULL;
        for(struct rd_mntentry *entry=old->entries;entry&&!error;entry=entry->next)
            error=rd_mntentry_add(&reverse,entry->mount,entry->root,entry->covered,entry->owner);
        while(reverse){
            struct rd_mntentry *entry=reverse;reverse=entry->next;
            entry->next=fresh->entries;fresh->entries=entry;
        }
    }else{
        struct rd_mnt_snapshot snapshot={fresh,vfs_context_current(),rd_linux_domain_id(p),0};
        error=vfs_iterate(0,rd_mnt_snapshot_one,&snapshot);
        if(!error)error=snapshot.error;
    }
    if(!error)error=rd_linux_mntns_replace(p,old?&old->base:NULL,&fresh->base);
    rd_linux_mount_command_end();
    if(old)rd_linux_mntns_release(&old->base);
    if(error)rd_linux_mntns_release(&fresh->base);
    return error;
}
bool
rd_linux_has_mount_view(proc_t p)
{
    if(!p||!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return false;
    struct rd_mntns *ns=rd_linux_mntns_hold(p);
    rd_linux_mntns_release(ns);
    return ns!=NULL;
}
bool
rd_linux_mntview_contains(proc_t p,mount_t mount)
{
    if(!p)return false;
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return false;
    bool found=false;
    lck_mtx_lock(&view->lock);
    for(struct rd_mntentry *entry=view->entries;entry;entry=entry->next)
        if(entry->mount==mount){found=true;break;}
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    return found;
}
/* The caller uses mount_drop, not mount_dropcrossref: this mount may never
 * have been associated with the global covered-vnode slot. */
mount_t
rd_linux_mntview_cross(proc_t p,vnode_t covered)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return NULL;
    mount_t mp=NULL;
    lck_mtx_lock(&view->lock);
    for(struct rd_mntentry *entry=view->entries;entry;entry=entry->next)
        if(entry->covered==covered){mp=entry->mount;mount_ref(mp,0);break;}
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    return mp;
}
bool
rd_linux_mount_is_owned(mount_t mp)
{
    return rd_mount_owner(mp)!=0;
}
static int
rd_mntview_detach(proc_t p,mount_t mp)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return EINVAL;
    struct rd_mntentry *removed=NULL;
    lck_mtx_lock(&view->lock);
    for(struct rd_mntentry **slot=&view->entries;*slot;slot=&(*slot)->next){
        if((*slot)->mount==mp){removed=*slot;*slot=removed->next;break;}
    }
    if(removed){
        removed->next=NULL;
        struct rd_mntentry **tail=&removed->next;
        /* Walk the disappearing branch while the original view stays locked. */
        for(struct rd_mntentry *parent=removed;parent;parent=parent->next){
            for(struct rd_mntentry **slot=&view->entries;*slot;){
                struct rd_mntentry *entry=*slot;
                if(vnode_mount(entry->covered)!=parent->mount){
                    slot=&entry->next;
                    continue;
                }
                *slot=entry->next;
                entry->next=NULL;
                *tail=entry;
                tail=&entry->next;
            }
        }
    }
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    if(!removed)return EINVAL;
    while(removed){
        struct rd_mntentry *entry=removed;
        removed=entry->next;
        rd_mntentry_release(entry);
    }
    return 0;
}

static int
rd_mntview_report(struct rd_mntns *base,struct rd_mount_report *report)
{
    struct rd_mntview *view=(struct rd_mntview *)base;
    mount_t root=report->target->p_fd.fd_rdir?vnode_mount(report->target->p_fd.fd_rdir):NULL;
    if(root&&rd_mount_report_one(root,report)==VFS_RETURNED_DONE)return 0;
    /* Keep an independent copy during path construction and copyout. */
    struct rd_mntentry *entries=NULL;
    int error=0;
    lck_mtx_lock(&view->lock);
    for(struct rd_mntentry *entry=view->entries;entry&&!error;entry=entry->next)
        if(entry->mount!=root)error=rd_mntentry_add(&entries,entry->mount,entry->root,entry->covered,entry->owner);
    lck_mtx_unlock(&view->lock);
    bool done=error!=0;
    while(entries){
        struct rd_mntentry *entry=entries;entries=entry->next;
        if(!done)done=rd_mount_report_one(entry->mount,report)==VFS_RETURNED_DONE;
        rd_mntentry_release(entry);
    }
    return error;
}
