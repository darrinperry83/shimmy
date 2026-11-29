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
    uint32_t restrictions;
    uint64_t peer_group;
};
struct rd_mntview {
    struct rd_mntns base;
    lck_mtx_t lock;
    struct rd_mntentry *entries;
    uint64_t move_generation;
    LIST_ENTRY(rd_mntview) registry;
};
int rd_build_path_in_mount_view(vnode_t,char *,int,int *,vfs_context_t,
    const void *,vnode_t);
static uint64_t rd_mntviews_live;
static int rd_mntviews_enabled;
/* Mount commands serialize mutations. The registry lock pins the view
 * storage during fanout, including a view whose last owner is exiting. */
static LCK_MTX_DECLARE(rd_mntviews_lock,&rd_mount_group);
static LIST_HEAD(,rd_mntview) rd_mntviews=LIST_HEAD_INITIALIZER(rd_mntviews);
static uint64_t rd_mntview_next_peer;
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
    lck_mtx_lock(&rd_mntviews_lock);
    LIST_REMOVE(view,registry);
    lck_mtx_unlock(&rd_mntviews_lock);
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
    lck_mtx_lock(&rd_mntviews_lock);
    LIST_INSERT_HEAD(&rd_mntviews,fresh,registry);
    lck_mtx_unlock(&rd_mntviews_lock);
    struct rd_mntview *old=(struct rd_mntview *)rd_linux_mntns_hold(p);
    rd_linux_mount_command_begin();
    if(old){
        /* Preserve the stacking order when taking another snapshot. Mount
         * commands serialize the source list while native refs are acquired. */
        struct rd_mntentry *reverse=NULL;
        fresh->move_generation=old->move_generation;
        for(struct rd_mntentry *entry=old->entries;entry&&!error;entry=entry->next){
            error=rd_mntentry_add(&reverse,entry->mount,entry->root,entry->covered,entry->owner);
            if(!error){
                reverse->restrictions=entry->restrictions;
                reverse->peer_group=entry->peer_group;
            }
        }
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

uint32_t
rd_mntview_path_restrictions(const void *snapshot,mount_t mount)
{
    for(const struct rd_mntentry *entry=snapshot;entry;entry=entry->next)
        if(entry->mount==mount)return entry->restrictions;
    return 0;
}

uint64_t
rd_mntview_path_peer_group(const void *snapshot,mount_t mount)
{
    for(const struct rd_mntentry *entry=snapshot;entry;entry=entry->next)
        if(entry->mount==mount)return entry->peer_group;
    return 0;
}

uint32_t
rd_linux_mntview_restrictions(proc_t p,mount_t mount)
{
    if(!p||!mount||!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return 0;
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return 0;
    lck_mtx_lock(&view->lock);
    uint32_t restrictions=rd_mntview_path_restrictions(view->entries,mount);
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    return restrictions;
}

/* A pinned map is passed into XNU's path builder. Its name-cache lock
 * must never nest a mount view lock or take new vnode references. */
vnode_t
rd_mntview_path_parent(const void *snapshot,mount_t mount)
{
    const struct rd_mntentry *entries=snapshot;
    for(const struct rd_mntentry *entry=entries;entry;entry=entry->next)
        if(entry->mount==mount)return entry->covered;
    return mount->mnt_vnodecovered;
}

static void
rd_mntentry_clear(struct rd_mntentry *entries)
{
    while(entries){
        struct rd_mntentry *entry=entries;
        entries=entry->next;
        rd_mntentry_release(entry);
    }
}

static int
rd_mntview_copy_locked(struct rd_mntview *view,struct rd_mntentry **copy)
{
    int error=0;
    for(struct rd_mntentry *entry=view->entries;entry&&!error;entry=entry->next){
        error=rd_mntentry_add(copy,entry->mount,entry->root,entry->covered,entry->owner);
        if(!error){
            (*copy)->restrictions=entry->restrictions;
            (*copy)->peer_group=entry->peer_group;
        }
    }
    return error;
}

int
rd_linux_mount_build_path(proc_t p,vnode_t vp,char *path,int capacity,
    int *length,vfs_context_t ctx,vnode_t root)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    struct rd_mntentry *entries=NULL;
    int error=0;
    if(view){
        lck_mtx_lock(&view->lock);
        if(view->move_generation)error=rd_mntview_copy_locked(view,&entries);
        lck_mtx_unlock(&view->lock);
        rd_linux_mntns_release(&view->base);
    }
    if(!error)
        error=rd_build_path_in_mount_view(vp,path,capacity,length,ctx,entries,root);
    rd_mntentry_clear(entries);
    return error;
}

uint64_t
rd_linux_mount_view_generation(proc_t p)
{
    if(!p||!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return 0;
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return 0;
    lck_mtx_lock(&view->lock);
    uint64_t generation=view->move_generation;
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    return generation;
}

int
rd_linux_mount_view_issubdir(proc_t p,vnode_t vp,vnode_t root,vfs_context_t ctx)
{
    char *path=kalloc_data(MAXPATHLEN,Z_WAITOK);
    if(!path)return ENOMEM;
    int length=MAXPATHLEN;
    int error=rd_linux_mount_build_path(p,vp,path,MAXPATHLEN,&length,ctx,root);
    kfree_data(path,MAXPATHLEN);
    return error;
}

int
rd_linux_mount_view_parent(proc_t p,mount_t mount,uint64_t generation,vnode_t *result)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return EAGAIN;
    vnode_t covered=NULLVP;
    uint32_t vid=0;
    lck_mtx_lock(&view->lock);
    bool changed=view->move_generation!=generation;
    if(!changed){
        for(struct rd_mntentry *entry=view->entries;entry;entry=entry->next){
            if(entry->mount!=mount)continue;
            covered=entry->covered;
            vid=vnode_vid(covered);
            vnode_hold(covered);
            break;
        }
    }
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    if(changed)return EAGAIN;
    if(!covered){
        if(rd_linux_mount_unpublished(mount))return ENOENT;
        covered=mount->mnt_vnodecovered;
        if(!covered||vnode_getwithref(covered))return ENOENT;
    }else{
        int error=vnode_getwithvid(covered,vid);
        vnode_drop(covered);
        if(error)return error;
    }
    *result=covered;
    return 0;
}

static struct rd_mntentry *
rd_mntview_entry(struct rd_mntview *view,mount_t mount)
{
    for(struct rd_mntentry *entry=view->entries;entry;entry=entry->next)
        if(entry->mount==mount)return entry;
    return NULL;
}

static uint64_t
rd_mntview_peer_group(struct rd_mntview *view,mount_t mount)
{
    struct rd_mntentry *entry=rd_mntview_entry(view,mount);
    return entry?entry->peer_group:0;
}

static bool
rd_mntview_under(struct rd_mntview *view,struct rd_mntentry *entry,mount_t mount,bool recursive)
{
    for(;entry;entry=rd_mntview_entry(view,vnode_mount(entry->covered))){
        if(entry->mount==mount)return true;
        if(!recursive)return false;
        if(vnode_mount(entry->covered)==mount)return true;
    }
    return false;
}

enum {RD_MOUNT_PRIVATE=1<<18,RD_MOUNT_SLAVE=1<<19,RD_MOUNT_SHARED=1<<20};

static int
rd_mntview_propagation(proc_t p,vnode_t root,uint64_t mode,bool recursive)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return ENOTSUP;
    mount_t mount=vnode_mount(root);
    struct rd_mntentry *target=rd_mntview_entry(view,mount);
    int error=0;
    if(!target&&mode==RD_MOUNT_SHARED)error=ENOTSUP;
    lck_mtx_lock(&view->lock);
    if(mode==RD_MOUNT_SLAVE){
        /* One-way propagation requires a master relationship. */
        for(struct rd_mntentry *entry=view->entries;entry&&!error;entry=entry->next)
            if(entry->peer_group&&rd_mntview_under(view,entry,mount,recursive))error=ENOTSUP;
    }
    if(!error){
        for(struct rd_mntentry *entry=view->entries;entry;entry=entry->next){
            if(!rd_mntview_under(view,entry,mount,recursive))continue;
            if(mode==RD_MOUNT_PRIVATE)entry->peer_group=0;
            else if(mode==RD_MOUNT_SHARED&&!entry->peer_group)entry->peer_group=++rd_mntview_next_peer;
        }
    }
    lck_mtx_unlock(&view->lock);
    rd_linux_mntns_release(&view->base);
    return error;
}

int
rd_linux_move_mount_path(proc_t p,user_addr_t from,user_addr_t to)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return ENOTSUP;
    vfs_context_t ctx=vfs_context_current();
    struct nameidata source,target;
    NDINIT(&source,LOOKUP,OP_MOUNT,FOLLOW|AUDITVNPATH1,UIO_USERSPACE64,from,ctx);
    int error=namei(&source);
    if(error)goto out;
    NDINIT(&target,LOOKUP,OP_MOUNT,FOLLOW|AUDITVNPATH1,UIO_USERSPACE64,to,ctx);
    error=namei(&target);
    if(!error){
        vnode_t covered=target.ni_vp;
        mount_t moving=vnode_mount(source.ni_vp);
        /* The old root remains pinned until the caller changes its root.
         * A move onto it only reparents the incoming mount in this view. */
        proc_dirs_lock_shared(p);
        bool moving_root=p->p_fd.fd_rdir==source.ni_vp;
        proc_dirs_unlock_shared(p);
        if(moving_root)error=EINVAL;
        else if(!vnode_isvroot(source.ni_vp))error=EINVAL;
        else if((vnode_vtype(source.ni_vp)==VDIR)!=(vnode_vtype(covered)==VDIR))error=EINVAL;
#if CONFIG_MACF
        if(!error)error=mac_mount_check_mount(ctx,covered,&target.ni_cnd,
            moving->mnt_vfsstat.f_fstypename);
#endif
        if(!error)error=vnode_ref(covered);
        if(!error){
            vnode_t previous=NULLVP;
            lck_mtx_lock(&view->lock);
            struct rd_mntentry *entry=rd_mntview_entry(view,moving);
            if(!entry||entry->root!=source.ni_vp)error=EINVAL;
            else if(rd_mntview_peer_group(view,vnode_mount(entry->covered)))error=EINVAL;
            else if(rd_mntview_peer_group(view,vnode_mount(covered)))error=ENOTSUP;
            for(mount_t parent=vnode_mount(covered);parent&&!error;){
                if(parent==moving){error=ELOOP;break;}
                struct rd_mntentry *link=rd_mntview_entry(view,parent);
                parent=link?vnode_mount(link->covered):NULL;
            }
            if(!error){
                previous=entry->covered;
                entry->covered=covered;
                view->move_generation++;
            }
            lck_mtx_unlock(&view->lock);
            vnode_rele(previous?previous:covered);
        }
        vnode_put(covered);
        nameidone(&target);
    }
    vnode_put(source.ni_vp);
    nameidone(&source);
out:
    rd_linux_mntns_release(&view->base);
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
static struct rd_mntentry *
rd_mntview_extract(struct rd_mntview *view,mount_t mp)
{
    struct rd_mntentry *removed=NULL;
    lck_mtx_lock(&view->lock);
    for(struct rd_mntentry **slot=&view->entries;*slot;slot=&(*slot)->next){
        if((*slot)->mount==mp){removed=*slot;*slot=removed->next;break;}
    }
    if(removed){
        if(view->move_generation)view->move_generation++;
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
    return removed;
}

static int
rd_mntview_detach(proc_t p,mount_t mp)
{
    struct rd_mntview *view=(struct rd_mntview *)rd_linux_mntns_hold(p);
    if(!view)return EINVAL;
    struct rd_mntentry *entry=rd_mntview_entry(view,mp);
    vnode_t covered=entry?entry->covered:NULLVP;
    mount_t parent=covered?vnode_mount(covered):NULL;
    uint64_t group=parent?rd_mntview_peer_group(view,parent):0;
    struct rd_mntentry *removed=rd_mntview_extract(view,mp);
    if(removed&&group){
        lck_mtx_lock(&rd_mntviews_lock);
        struct rd_mntview *peer;
        LIST_FOREACH(peer,&rd_mntviews,registry){
            if(peer==view||rd_mntview_peer_group(peer,parent)!=group)continue;
            struct rd_mntentry *other=rd_mntview_entry(peer,mp);
            if(!other||other->covered!=covered)continue;
            struct rd_mntentry *branch=rd_mntview_extract(peer,mp);
            if(branch){
                struct rd_mntentry *last=branch;
                while(last->next)last=last->next;
                last->next=removed;
                removed=branch;
            }
        }
        lck_mtx_unlock(&rd_mntviews_lock);
    }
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
    /* Keep an independent copy during path construction and copyout. */
    struct rd_mntentry *entries=NULL;
    int error=0;
    lck_mtx_lock(&view->lock);
    error=rd_mntview_copy_locked(view,&entries);
    lck_mtx_unlock(&view->lock);
    bool done=error!=0;
    report->entries=entries;
    if(!done&&root)done=rd_mount_report_one(root,report)==VFS_RETURNED_DONE;
    for(struct rd_mntentry *entry=entries;entry&&!done;entry=entry->next)
        if(entry->mount!=root)done=rd_mount_report_one(entry->mount,report)==VFS_RETURNED_DONE;
    report->entries=NULL;
    rd_mntentry_clear(entries);
    return error;
}
