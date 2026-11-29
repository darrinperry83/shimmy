/* Vnodes for a Linux-domain bind mount. The native
 * bindfs cache keeps each attachment's vnode identity separate while the
 * backing filesystem supplies file data, attributes, and directory entries. */
#include <security/mac_framework.h>
#include <sys/file.h>

vop_t *rd_bind_vnode_ops;
uint32_t rd_linux_mntview_restrictions(proc_t,mount_t);

static bool
rd_bind_readonly(vnode_t vnode,vfs_context_t ctx)
{
    mount_t mount=vnode_mount(vnode);
    return vfs_isrdonly(mount)||(rd_linux_mntview_restrictions(vfs_context_proc(ctx),mount)&MNT_RDONLY);
}

bool
rd_bind_source_type(vnode_t source)
{
    enum vtype type = vnode_vtype(source);
    if (type != VCHR)
        return type == VDIR || type == VREG || type == VLNK;
    /* These aliases can only name devices furnished by the Linux domain. */
    while (!strcmp(vnode_mount(source)->mnt_vfsstat.f_fstypename, "rdbindfs"))
        source = BINDVPTOLOWERVP(source);
    const char *fs = vnode_mount(source)->mnt_vfsstat.f_fstypename;
    return !strcmp(fs, "rddevfs") || !strcmp(fs, "rddevpts");
}

static int
rd_bind_lookup(struct vnop_lookup_args *args)
{
    vnode_t directory = args->a_dvp;
    struct componentname *name = args->a_cnp;
    if (name->cn_flags & ISDOTDOT ||
        (name->cn_namelen == 1 && name->cn_nameptr[0] == '.'))
        return bind_lookup(args);

    vnode_t lower = BINDVPTOLOWERVP(directory), child = NULLVP;
    int error = vnode_getwithref(lower);
    if (error)
        return error;
    error = vnode_authorize(lower, NULLVP, KAUTH_VNODE_SEARCH, args->a_context);
#if CONFIG_MACF
    if (!error)
        error = mac_vnode_check_lookup(args->a_context, lower, name);
#endif
    if (!error)
        error = VNOP_LOOKUP(lower, &child, name, args->a_context);
    if (!error) {
        if (!rd_bind_source_type(child))
            error = ENOTSUP;
        else
            error = bind_nodeget(vnode_mount(directory), child, directory,
                args->a_vpp, name, 0);
    }
    if (child)
        vnode_put(child);
    vnode_put(lower);
    return error;
}

static int
rd_bind_getattr(struct vnop_getattr_args *args)
{
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    int error = vnode_getwithref(lower);
    if (!error) {
        error = VNOP_GETATTR(lower, args->a_vap, args->a_context);
        vnode_put(lower);
    }
    return error;
}

static int
rd_bind_readdir(struct vnop_readdir_args *args)
{
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    int error = vnode_getwithref(lower);
    if (!error) {
        error = VNOP_READDIR(lower, args->a_uio, args->a_flags,
            args->a_eofflag, args->a_numdirent, args->a_context);
        vnode_put(lower);
    }
    return error;
}

static int
rd_bind_change_directory(vnode_t directory, vnode_t child,
    struct componentname *name, struct vnode_attr *attr, vnode_t *result,
    vfs_context_t ctx, bool is_directory, char *symlink_target)
{
    vnode_t lower = BINDVPTOLOWERVP(directory);
    int error = vnode_getwithref(lower);
    if (error)
        return error;
    vnode_t entry = child ? BINDVPTOLOWERVP(child) : NULLVP;
    if (entry && (error = vnode_getwithref(entry))) {
        vnode_put(lower);
        return error;
    }
    if (rd_bind_readonly(directory,ctx) || vfs_isrdonly(vnode_mount(lower)))
        error = EROFS;
    if (!error) {
        kauth_action_t action = entry ? KAUTH_VNODE_DELETE_CHILD :
            is_directory ? KAUTH_VNODE_ADD_SUBDIRECTORY : KAUTH_VNODE_ADD_FILE;
        error = vnode_authorize(lower, NULLVP, action, ctx);
    }
    if (!error && entry)
        error = vnode_authorize(entry, lower, KAUTH_VNODE_DELETE, ctx);
#if CONFIG_MACF
    if (!error)
        error = entry ? mac_vnode_check_unlink(ctx, lower, entry, name) :
            mac_vnode_check_create(ctx, lower, name, attr);
#endif
    if (!error && entry)
        error = is_directory ? VNOP_RMDIR(lower, entry, name, ctx) :
            VNOP_REMOVE(lower, entry, name, 0, ctx);
    else if (!error) {
        if (symlink_target) {
            error = VNOP_SYMLINK(lower, &entry, name, attr, symlink_target, ctx);
#if CONFIG_MACF
            if (!error && entry)
                error = vnode_label(vnode_mount(lower), lower, entry, name,
                    VNODE_LABEL_CREATE, ctx);
#endif
        } else {
            error = is_directory ? VNOP_MKDIR(lower, &entry, name, attr, ctx) :
                VNOP_CREATE(lower, &entry, name, attr, ctx);
        }
        if (!error && entry)
            error = bind_nodeget(vnode_mount(directory), entry, directory,
                result, name, 0);
    }
    if (entry)
        vnode_put(entry);
    vnode_put(lower);
    return error;
}

static int
rd_bind_create(struct vnop_create_args *args)
{
    if (args->a_vap->va_type != VREG)
        return ENOTSUP;
    return rd_bind_change_directory(args->a_dvp, NULLVP, args->a_cnp,
        args->a_vap, args->a_vpp, args->a_context, false, NULL);
}

static int
rd_bind_mkdir(struct vnop_mkdir_args *args)
{
    return rd_bind_change_directory(args->a_dvp, NULLVP, args->a_cnp,
        args->a_vap, args->a_vpp, args->a_context, true, NULL);
}

static int
rd_bind_symlink(struct vnop_symlink_args *args)
{
    return rd_bind_change_directory(args->a_dvp, NULLVP, args->a_cnp,
        args->a_vap, args->a_vpp, args->a_context, false, args->a_target);
}

static int
rd_bind_remove(struct vnop_remove_args *args)
{
    if (args->a_flags)
        return ENOTSUP;
    return rd_bind_change_directory(args->a_dvp, args->a_vp, args->a_cnp,
        NULL, NULL, args->a_context, false, NULL);
}

static int
rd_bind_rmdir(struct vnop_rmdir_args *args)
{
    return rd_bind_change_directory(args->a_dvp, args->a_vp, args->a_cnp,
        NULL, NULL, args->a_context, true, NULL);
}

static int
rd_bind_open(struct vnop_open_args *args)
{
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    int error = vnode_getwithref(lower);
    if (error)
        return error;
    if (vnode_vtype(lower) == VCHR && (vnode_mount(args->a_vp)->mnt_flag & MNT_NODEV))
        error = EACCES;
    else if (vnode_vtype(lower) != VCHR && (args->a_mode & FWRITE) && (rd_bind_readonly(args->a_vp,args->a_context) ||
        vfs_isrdonly(vnode_mount(lower))))
        error = EROFS;
#if CONFIG_MACF
    if (!error)
        error = mac_vnode_check_open(args->a_context, lower, args->a_mode);
#endif
    if (!error)
        error = VNOP_OPEN(lower, args->a_mode, args->a_context);
    vnode_put(lower);
    return error;
}

static int
rd_bind_setattr(struct vnop_setattr_args *args)
{
    struct vnode_attr *attr = args->a_vap;
    const uint64_t permissions = VNODE_ATTR_va_mode | VNODE_ATTR_va_uid | VNODE_ATTR_va_gid;
    if (!attr->va_active)
        return 0;
    if ((attr->va_active & ~permissions) && attr->va_active != VNODE_ATTR_va_data_size)
        return ENOTSUP;

    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    vfs_context_t ctx = args->a_context;
    int error = vnode_getwithref(lower);
    if (error)
        return error;
    if (rd_bind_readonly(args->a_vp,ctx) || vfs_isrdonly(vnode_mount(lower))) {
        vnode_put(lower);
        return EROFS;
    }

    bool change_owner = VATTR_IS_ACTIVE(attr, va_uid) || VATTR_IS_ACTIVE(attr, va_gid);
    bool change_mode = VATTR_IS_ACTIVE(attr, va_mode);
#if CONFIG_MACF
    uid_t uid = VATTR_IS_ACTIVE(attr, va_uid) ? attr->va_uid : (uid_t)-1;
    gid_t gid = VATTR_IS_ACTIVE(attr, va_gid) ? attr->va_gid : (gid_t)-1;
    if (change_mode)
        error = mac_vnode_check_setmode(ctx, lower, (mode_t)attr->va_mode);
    if (!error && change_owner)
        error = mac_vnode_check_setowner(ctx, lower, uid, gid);
    if (VATTR_IS_ACTIVE(attr, va_data_size))
        error = mac_vnode_check_truncate(ctx, vfs_context_ucred(ctx), lower);
#endif

    if (!error && (change_owner || change_mode)) {
        /* Serialize and authorize on the shared inode so aliases and the
         * source path enforce the same owner, group and set-ID rules. */
        error = vnode_chmod_chown_busy(lower);
        if (!error) {
            kauth_action_t action = 0;
            error = vnode_authattr(lower, attr, &action, ctx);
            if (!error && action)
                error = vnode_authorize(lower, NULLVP, action, ctx);
            if (error == EACCES)
                error = EPERM;
            if (!error)
                error = vnode_setattr(lower, attr, ctx);
            vnode_chmod_chown_unbusy(lower);
        }
    } else if (!error) {
        error = vnode_setattr(lower, attr, ctx);
    }
#if CONFIG_MACF
    if (!error && change_mode)
        mac_vnode_notify_setmode(ctx, lower, (mode_t)attr->va_mode);
    if (!error && change_owner)
        mac_vnode_notify_setowner(ctx, lower, uid, gid);
#endif
    vnode_put(lower);
    return error;
}

static int
rd_bind_mmap_check(__unused struct vnop_mmap_check_args *args)
{
    /* A second pager would lose coherence with mappings of the source. */
    return ENODEV;
}

/* Keep the alias as the open file, but page through the original vnode.
 * Each bind node holds its lower vnode, including intermediate aliases. */
int
rd_linux_bind_mmap_backing(proc_t p, vnode_t alias, vnode_t *backing, uint32_t *restrictions)
{
    if (alias->v_op != rd_bind_vnode_ops)
        return 0;

    vnode_t vp = alias;
    while (vp->v_op == rd_bind_vnode_ops) {
        mount_t mount = vnode_mount(vp);
        *restrictions |= vnode_vfsvisflags(vp) | rd_linux_mntview_restrictions(p, mount);
        vp = BINDVPTOLOWERVP(vp);
    }
    int error = vnode_getwithref(vp);
    if (error)
        return error;
    *restrictions |= vnode_vfsvisflags(vp);
    *backing = vp;
    return 0;
}

static int
rd_bind_read(struct vnop_read_args *args)
{
    if (vnode_vtype(args->a_vp) != VCHR)
        return bindfs_read(args);
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    int error = vnode_getwithref(lower);
    if (!error) {
        error = VNOP_READ(lower, args->a_uio, args->a_ioflag, args->a_context);
        vnode_put(lower);
    }
    return error;
}

static int
rd_bind_ioctl(struct vnop_ioctl_args *args)
{
    if (vnode_vtype(args->a_vp) != VCHR)
        return bindfs_default((struct vnop_generic_args *)args);
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    int error = vnode_getwithref(lower);
    if (!error) {
        error = VNOP_IOCTL(lower, args->a_command, args->a_data, args->a_fflag, args->a_context);
        vnode_put(lower);
    }
    return error;
}

static int
rd_bind_select(struct vnop_select_args *args)
{
    if (vnode_vtype(args->a_vp) != VCHR)
        return bindfs_default((struct vnop_generic_args *)args);
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    if (vnode_getwithref(lower))
        return 0;
    int ready = VNOP_SELECT(lower, args->a_which, args->a_fflags, args->a_wql, args->a_context);
    vnode_put(lower);
    return ready;
}

static int
rd_bind_write(struct vnop_write_args *args)
{
    vnode_t lower = BINDVPTOLOWERVP(args->a_vp);
    int error = vnode_getwithref(lower);
    if (error)
        return error;
    if (vnode_vtype(lower) != VCHR &&
        (rd_bind_readonly(args->a_vp,args->a_context) || vfs_isrdonly(vnode_mount(lower))))
        error = EROFS;
#if CONFIG_MACF
    if (!error)
        error = mac_vnode_check_write(args->a_context,
            vfs_context_ucred(args->a_context), lower);
#endif
    if (!error)
        error = VNOP_WRITE(lower, args->a_uio, args->a_ioflag, args->a_context);
    vnode_put(lower);
    return error;
}

static const struct vnodeopv_entry_desc rd_bind_entries[] = {
    {&vnop_default_desc, (vop_t)bindfs_default},
    {&vnop_lookup_desc, (vop_t)rd_bind_lookup},
    {&vnop_getattr_desc, (vop_t)rd_bind_getattr},
    {&vnop_readdir_desc, (vop_t)rd_bind_readdir},
    {&vnop_create_desc, (vop_t)rd_bind_create},
    {&vnop_mkdir_desc, (vop_t)rd_bind_mkdir},
    {&vnop_symlink_desc, (vop_t)rd_bind_symlink},
    {&vnop_remove_desc, (vop_t)rd_bind_remove},
    {&vnop_rmdir_desc, (vop_t)rd_bind_rmdir},
    {&vnop_open_desc, (vop_t)rd_bind_open},
    {&vnop_setattr_desc, (vop_t)rd_bind_setattr},
    {&vnop_mmap_check_desc, (vop_t)rd_bind_mmap_check},
    {&vnop_close_desc, (vop_t)bindfs_close},
    {&vnop_read_desc, (vop_t)rd_bind_read},
    {&vnop_write_desc, (vop_t)rd_bind_write},
    {&vnop_ioctl_desc, (vop_t)rd_bind_ioctl},
    {&vnop_select_desc, (vop_t)rd_bind_select},
    {&vnop_readlink_desc, (vop_t)bindfs_readlink},
    {&vnop_fsync_desc, (vop_t)bindfs_fsync},
    {&vnop_pathconf_desc, (vop_t)bindfs_pathconf},
    {&vnop_inactive_desc, (vop_t)bind_inactive},
    {&vnop_reclaim_desc, (vop_t)bind_reclaim},
    {NULL, NULL},
};

const struct vnodeopv_desc rd_bind_opv = {&rd_bind_vnode_ops, rd_bind_entries};
