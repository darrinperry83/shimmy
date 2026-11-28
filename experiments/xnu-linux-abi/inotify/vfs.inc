/* Native VFS mutations carry their exact component names. No directory
 * snapshots or pathname polling; the held vnode reference owns watch identity. */
static uint32_t rd_ino_cookie;
static void rd_ino_emit_vnode_locked(vnode_t vp,uint32_t event,uint32_t cookie,
    const char *name,unsigned length,struct rd_ino_watch **retired)
{
    struct rd_ino_watch *watch,*next;
    LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(watch->vnode==vp&&(watch->mask&event&0xfff)){
        lck_mtx_lock(&watch->owner->lock);
        rd_ino_push_named(watch->owner,watch->wd,event,cookie,name,length);
        lck_mtx_unlock(&watch->owner->lock);
        if(watch->mask&0x80000000U)rd_ino_retire(watch,0,true,retired);
    }
}

/* vn_close holds the child iocount. Take the parent and component name
 * together through XNU before taking the watch registry lock. */
void rd_linux_inotify_vnode_close(vnode_t vp, int flags)
{
    if (!(flags & (FREAD | FWRITE)) || (flags & O_EVTONLY) ||
        !os_atomic_load(&rd_ino_vnode_watches, relaxed)) return;

    uint32_t event = (flags & FWRITE) ? 8U : 16U;
    if (vnode_isdir(vp)) event |= 0x40000000U;
    vnode_t parent = NULLVP;
    const char *name = NULL;
    if (!vnode_isvroot(vp)) vnode_getparent_and_name(vp, &parent, &name);
    struct rd_ino_watch *retired = NULL;
    lck_mtx_lock(&rd_ino_registry_lock);
    rd_ino_emit_vnode_locked(vp, event, 0, NULL, 0, &retired);
    if (parent && name) {
        rd_ino_emit_vnode_locked(parent, event, 0, name, (unsigned)strlen(name), &retired);
    }
    lck_mtx_unlock(&rd_ino_registry_lock);
    rd_ino_free_retired(retired);
    if (name) vnode_putname(name);
    if (parent) vnode_put(parent);
}
void rd_linux_inotify_vfs_create(vnode_t parent,vnode_t vp,struct componentname *cnp)
{
    if(!vp||!os_atomic_load(&rd_ino_vnode_watches,relaxed))return;
    uint32_t event=0x100U|(vnode_isdir(vp)?0x40000000U:0);
    struct rd_ino_watch *retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
    rd_ino_emit_vnode_locked(parent,event,0,cnp->cn_nameptr,(unsigned)cnp->cn_namelen,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
void rd_linux_inotify_vfs_remove(vnode_t parent,vnode_t vp,struct componentname *cnp,vfs_context_t ctx)
{
    if(!vp||!os_atomic_load(&rd_ino_vnode_watches,relaxed))return;
    bool gone=vnode_isdir(vp);uint32_t directory=gone?0x40000000U:0;
    if(!gone){struct vnode_attr va;VATTR_INIT(&va);VATTR_WANTED(&va,va_nlink);
        gone=!vnode_getattr(vp,&va,ctx)&&VATTR_IS_SUPPORTED(&va,va_nlink)&&va.va_nlink==0;}
    struct rd_ino_watch *watch,*next,*retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
    rd_ino_emit_vnode_locked(parent,0x200U|directory,0,cnp->cn_nameptr,(unsigned)cnp->cn_namelen,&retired);
    if(gone)LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(watch->vnode==vp)
        rd_ino_retire(watch,(watch->mask&0x400U)?(0x400U|directory):0,true,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
void rd_linux_inotify_vfs_rename(vnode_t from,vnode_t vp,struct componentname *fcnp,
    vnode_t to,vnode_t old,struct componentname *tcnp,vfs_context_t ctx)
{
    if(!vp||vp==old||!os_atomic_load(&rd_ino_vnode_watches,relaxed))return;
    uint32_t cookie=os_atomic_inc_orig(&rd_ino_cookie,relaxed);
    if(!cookie)cookie=os_atomic_inc_orig(&rd_ino_cookie,relaxed);
    uint32_t directory=vnode_isdir(vp)?0x40000000U:0;
    struct rd_ino_watch *retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
    rd_ino_emit_vnode_locked(from,0x40U|directory,cookie,fcnp->cn_nameptr,(unsigned)fcnp->cn_namelen,&retired);
    rd_ino_emit_vnode_locked(to,0x80U|directory,cookie,tcnp->cn_nameptr,(unsigned)tcnp->cn_namelen,&retired);
    rd_ino_emit_vnode_locked(vp,0x800U|directory,0,NULL,0,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
    /* Replacement invalidates the old inode watch when its last link is gone.
     * Do not emit an extra directory DELETE for rename-over. */
    if(old){bool gone=vnode_isdir(old);struct vnode_attr va;VATTR_INIT(&va);VATTR_WANTED(&va,va_nlink);
        if(!gone)gone=!vnode_getattr(old,&va,ctx)&&VATTR_IS_SUPPORTED(&va,va_nlink)&&!va.va_nlink;
        if(gone){struct rd_ino_watch *watch,*next;retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
            LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(watch->vnode==old)rd_ino_retire(watch,(watch->mask&0x400U)?0x400U:0,true,&retired);
            lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);}}
}
void rd_linux_inotify_vfs_write(vnode_t vp)
{
    if(!os_atomic_load(&rd_ino_vnode_watches,relaxed))return;
    struct rd_ino_watch *retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
    rd_ino_emit_vnode_locked(vp,2,0,NULL,0,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
