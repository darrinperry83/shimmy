/* A private mount endpoint. A native mount by filesystem name cannot supply
 * the kernel-resolved source vnode that this endpoint requires. */
#include <miscfs/bindfs/bindfs.h>
#include <bindfs.h>

extern const struct vnodeopv_desc rd_bind_opv;
bool rd_bind_source_type(vnode_t);
static vfstable_t rd_bind_table;

static const unsigned rd_bind_inherited_flags =
    MNT_RDONLY | MNT_NOSUID | MNT_NODEV | MNT_NOEXEC | MNT_NOATIME | MNT_STRICTATIME;

static mount_t rd_bind_backing_mount(mount_t);

static int
rd_bind_mount(mount_t mp, vnode_t source, user_addr_t data, vfs_context_t ctx)
{
    proc_t p = vfs_context_proc(ctx);
    int error = rd_linux_mount_authorize(p);
    if (error)
        return error;
    if (mp->mnt_flag & MNT_UPDATE) {
        if (data)
            return EINVAL;
        const unsigned restrictions = MNT_RDONLY | MNT_NOSUID | MNT_NODEV | MNT_NOEXEC;
        mp->mnt_flag |= rd_bind_backing_mount(mp)->mnt_flag & restrictions;
        return 0;
    }
    if (!source || data)
        return EINVAL;
    mount_t lower = vnode_mount(source);
    const char *lower_type = lower->mnt_vfsstat.f_fstypename;
    bool owned = rd_mount_owner(lower) == rd_linux_domain_id(p);
    if (rd_linux_has_mount_view(p)) {
        if (!rd_bind_source_type(source))
            return ENOTSUP;
        if (!owned) {
            proc_dirs_lock_shared(p);
            vnode_t root = p->p_fd.fd_rdir;
            bool root_volume = root && vnode_isvroot(root) && vnode_mount(root) == lower;
            proc_dirs_unlock_shared(p);
            if (!root_volume || strcmp(lower_type, "apfs"))
                return EPERM;
        }
    } else {
        if (!owned)
            return EPERM;
        if (vnode_vtype(source) != VDIR || strcmp(lower_type, "tmpfs"))
            return ENOTSUP;
    }

    vnode_t root;
    error = bind_nodeget(mp, source, NULLVP, &root, NULL, 1);
    if (error)
        return error;
    error = vnode_ref(root);
    if (error)
        vnode_recycle(root);
    vnode_put(root);
    if (error)
        return error;
    vfs_setfsprivate(mp, root);
    /* The source can change permissions without touching an alias vnode. */
    vfs_setauthcache_ttl(mp, 0);
    vfs_getnewfsid(mp);
    mp->mnt_flag |= MNT_DONTBROWSE | MNT_LOCAL | (lower->mnt_flag & rd_bind_inherited_flags);
    return 0;
}

static int
rd_bind_root(mount_t mp, vnode_t *result, __unused vfs_context_t ctx)
{
    vnode_t root = vfs_fsprivate(mp);
    int error = vnode_getwithref(root);
    if (!error)
        *result = root;
    return error;
}

static int
rd_bind_unmount(mount_t mp, int flags, __unused vfs_context_t ctx)
{
    vnode_t root = vfs_fsprivate(mp);
    int error = vnode_getalways(root);
    if (error)
        return error;
    error = vflush(mp, root, (flags & MNT_FORCE) ? FORCECLOSE : 0);
    if (!error && !(flags & MNT_FORCE) && vnode_isinuse(root, 1))
        error = EBUSY;
    if (!error) {
        vnode_rele(root);
        vnode_recycle(root);
    }
    vnode_put(root);
    if (!error) {
        vfs_setfsprivate(mp, NULL);
        (void)vflush(mp, NULLVP, FORCECLOSE);
    }
    return error;
}

static mount_t
rd_bind_backing_mount(mount_t mp)
{
    vnode_t root = vfs_fsprivate(mp);
    return vnode_mount(BINDVPTOLOWERVP(root));
}

static int
rd_bind_source_path(mount_t mp, char *path, int capacity, vfs_context_t ctx)
{
    vnode_t lower=BINDVPTOLOWERVP((vnode_t)vfs_fsprivate(mp));
    while(!strcmp(vnode_mount(lower)->mnt_vfsstat.f_fstypename,"rdbindfs"))
        lower=BINDVPTOLOWERVP(lower);
    int error=vnode_getwithref(lower);
    if(!error){
        error=build_path(lower,path,capacity,&capacity,
            BUILDPATH_VOLUME_RELATIVE|BUILDPATH_NO_FIRMLINK|BUILDPATH_NO_PROCROOT,ctx);
        vnode_put(lower);
    }
    return error;
}

static mount_t
rd_bind_storage_mount(mount_t mp)
{
    do {
        mp = rd_bind_backing_mount(mp);
    } while (!strcmp(mp->mnt_vfsstat.f_fstypename, "rdbindfs"));
    return mp;
}

static dev_t
rd_mount_device(mount_t mp)
{
    const struct vfsstatfs *stats = &mp->mnt_vfsstat;
    dev_t device = stats->f_fsid.val[0];

    /* The APFS volume is mounted by XNU and has no Linux block node.
     * Report it as anonymous to Linux while retaining the native volume
     * minor to distinguish APFS volumes and preserve bind identity. */
    if (!strcmp(stats->f_fstypename, "apfs"))
        return makedev(0, minor(device));
    return device;
}

void
rd_linux_stat_device(vnode_t vp, dev_t *device)
{
    mount_t mp = vnode_mount(vp);
    if (!strcmp(mp->mnt_vfsstat.f_fstypename, "rdbindfs"))
        *device = rd_mount_device(rd_bind_storage_mount(mp));
    else if (!strcmp(mp->mnt_vfsstat.f_fstypename, "apfs"))
        *device = rd_mount_device(mp);
}

static void
rd_bind_statfs_identity(mount_t mp, struct statfs64 *stats)
{
    if (!strcmp(stats->f_fstypename, "rdbindfs")) {
        mount_t storage = rd_bind_storage_mount(mp);
        stats->f_fsid = storage->mnt_vfsstat.f_fsid;
        strlcpy(stats->f_fstypename, storage->mnt_vfsstat.f_fstypename,
            sizeof(stats->f_fstypename));
    }
}

static int
rd_bind_stat(mount_t mp, struct vfs_attr *attrs, vfs_context_t ctx)
{
    return VFS_GETATTR(rd_bind_backing_mount(mp), attrs, ctx);
}

static int
rd_bind_sync(mount_t mp, int waitfor, vfs_context_t ctx)
{
    mount_t lower = rd_bind_backing_mount(mp);
    int error = vfs_busy(lower, LK_NOWAIT);
    if (!error) {
        error = VFS_SYNC(lower, waitfor, ctx);
        vfs_unbusy(lower);
    }
    return error;
}

static int rd_mntview_propagation(proc_t,vnode_t,uint64_t,bool);

int
rd_linux_bind_propagation(proc_t p, user_addr_t path,uint64_t mode,bool recursive)
{
    int error = rd_linux_mount_authorize(p);
    if (error)
        return error;
    struct nameidata nd;
    NDINIT(&nd, LOOKUP, OP_MOUNT, FOLLOW | AUDITVNPATH1, UIO_USERSPACE64,
        path, vfs_context_current());
    error = namei(&nd);
    if (error)
        return error;
    vnode_t root = nd.ni_vp;
    mount_t mp = vnode_mount(root);
    if(rd_linux_has_mount_view(p)){
        proc_dirs_lock_shared(p);
        bool view_root=root==p->p_fd.fd_rdir&&vnode_isvroot(root);
        proc_dirs_unlock_shared(p);
        if(!view_root&&(!vnode_isvroot(root)||!rd_linux_mntview_contains(p,mp)))error=EINVAL;
        if(!error)error=rd_mntview_propagation(p,root,mode,recursive);
    }else if (rd_mount_owner(mp) != rd_linux_domain_id(p))
        error = EPERM;
    else if (!vnode_isvroot(root) || strcmp(mp->mnt_vfsstat.f_fstypename, "rdbindfs"))
        error = ENOTSUP;
    nameidone(&nd);
    vnode_put(root);
    return error;
}

static struct vfsops rd_bind_vfs_ops = {
    .vfs_mount = rd_bind_mount,
    .vfs_unmount = rd_bind_unmount,
    .vfs_root = rd_bind_root,
    .vfs_getattr = rd_bind_stat,
    .vfs_sync = rd_bind_sync,
};

static int
rd_bind_register(void)
{
    static const struct vnodeopv_desc *opvs[] = {&rd_bind_opv};
    lck_mtx_lock(&rd_rt_register_lock);
    int error = 0;
#if !BINDFS
    static bool cache_ready;
    if (!cache_ready) {
        error = bindfs_init(NULL);
        if (error)
            error = ENOMEM;
        else
            cache_ready = true;
    }
#endif
    if (!error && !rd_bind_table) {
        struct vfs_fsentry entry = {
            .vfe_vfsops = &rd_bind_vfs_ops, .vfe_vopcnt = 1, .vfe_opvdescs = opvs,
            .vfe_flags = VFS_TBLTHREADSAFE | VFS_TBLNOTYPENUM | VFS_TBL64BITREADY,
        };
        strlcpy(entry.vfe_fsname, "rdbindfs", sizeof(entry.vfe_fsname));
        error = vfs_fsadd(&entry, &rd_bind_table);
    }
    lck_mtx_unlock(&rd_rt_register_lock);
    return error;
}
