/* Construct every clone before publishing the new branch in the caller's
 * mount view. Files remain backed by their original filesystem vnodes. */
static int
rd_bind_stage_one(proc_t p, struct rd_mntentry **slot, vnode_t source,
    vnode_t covered)
{
    struct rd_fscontext *fs = rd_fs_allocate(p);
    if (!fs)
        return ENOMEM;
    fs->kind = RD_FS_BIND;
    int error = rd_fs_create(p, fs, source);
    if (!error)
        error = rd_fs_stage_attachment(fs, slot, covered);
    rd_fs_release(fs);
    return error;
}

static int
rd_bind_volume_path(vnode_t vnode, char *path, vfs_context_t ctx)
{
    int length = MAXPATHLEN;
    return build_path(vnode, path, MAXPATHLEN, &length,
        BUILDPATH_VOLUME_RELATIVE | BUILDPATH_NO_PROCROOT |
        BUILDPATH_NO_FIRMLINK | BUILDPATH_CHECK_MOVED, ctx);
}

static int
rd_bind_stage_child(proc_t p, struct rd_mntentry **slot,
    struct rd_mntentry *existing, struct rd_mntentry *alias,
    vnode_t source, const char *base, size_t prefix, char *path, vfs_context_t ctx)
{
    /* An overmount of the source mount's root has no relative path. */
    if (existing->covered == source) {
        int error = vnode_getwithref(alias->root);
        if (!error) {
            error = vnode_getwithref(existing->root);
            if (!error) {
                error = rd_bind_stage_one(p, slot, existing->root, alias->root);
                vnode_put(existing->root);
            }
            vnode_put(alias->root);
        }
        return error;
    }
    int error = vnode_getwithref(existing->covered);
    if (error)
        return error;
    error = rd_bind_volume_path(existing->covered, path, ctx);
    vnode_put(existing->covered);
    if (error)
        return error;
    if (strncmp(base, path, prefix) || path[prefix] != '/' || !path[prefix + 1])
        return 0;

    struct nameidata nd;
    NDINIT(&nd, LOOKUP, OP_LOOKUP, USEDVP | NOCROSSMOUNT, UIO_SYSSPACE,
        CAST_USER_ADDR_T(path + prefix + 1), ctx);
    nd.ni_flag |= NAMEI_NOFOLLOW_ANY;
    nd.ni_dvp = alias->root;
    error = namei(&nd);
    if (!error) {
        /* A concurrent rename must not graft a submount on the replacement. */
        if (vnode_mount(nd.ni_vp) != alias->mount ||
            BINDVPTOLOWERVP(nd.ni_vp) != existing->covered) {
            error = EAGAIN;
        } else if (!(error = vnode_getwithref(existing->root))) {
            error = rd_bind_stage_one(p, slot, existing->root, nd.ni_vp);
            vnode_put(existing->root);
        }
        vnode_put(nd.ni_vp);
        nameidone(&nd);
    }
    return error;
}

int
rd_linux_bind_tree(proc_t p, user_addr_t from, user_addr_t to)
{
    struct rd_mntview *view = (struct rd_mntview *)rd_linux_mntns_hold(p);
    if (!view)
        return ENOTSUP;

    vfs_context_t ctx = vfs_context_current();
    struct nameidata src, dst;
    struct rd_mntentry *staged = NULL;
    NDINIT(&src, LOOKUP, OP_MOUNT, FOLLOW | AUDITVNPATH1, UIO_USERSPACE64, from, ctx);
    int error = namei(&src);
    if (error)
        goto out;
    NDINIT(&dst, LOOKUP, OP_MOUNT, FOLLOW | WANTPARENT | AUDITVNPATH1,
        UIO_USERSPACE64, to, ctx);
    error = namei(&dst);
    if (!error) {
        vnode_t covered = dst.ni_vp;
        if (rd_mntview_peer_group(view, vnode_mount(covered)) ||
            rd_mntview_peer_group(view, vnode_mount(src.ni_vp)))
            error = ENOTSUP;
        else
            error = prepare_coveredvp(covered, ctx, &dst.ni_cnd, "rdbindfs", 0);
        if (!error) {
            error = rd_bind_stage_one(p, &staged, src.ni_vp, covered);
            vnode_lock_spin(covered);
            CLR(covered->v_flag, VMOUNT);
            wakeup(&covered->v_flag);
            vnode_unlock(covered);
        }
        vnode_put(covered);
        vnode_put(dst.ni_dvp);
        nameidone(&dst);
    }
    vnode_put(src.ni_vp);
    nameidone(&src);
    if (error)
        goto out;

    char *paths = kalloc_data(2 * MAXPATHLEN, Z_WAITOK);
    if (!paths) {
        error = ENOMEM;
        goto out;
    }
    char *path = paths + MAXPATHLEN;
    struct rd_mntentry **tail = &staged->next;
    /* The mount command lock serializes mutations of the source view during
     * this breadth-first walk. Clones have distinct covered vnodes. */
    for (struct rd_mntentry *alias = staged; alias && !error; alias = alias->next) {
        vnode_t source = BINDVPTOLOWERVP(alias->root);
        error = vnode_getwithref(source);
        if (error)
            break;
        error = rd_bind_volume_path(source, paths, ctx);
        vnode_put(source);
        if (error)
            break;
        size_t prefix = !strcmp(paths, "/") ? 0 : strlen(paths);
        for (struct rd_mntentry *entry = view->entries; entry && !error; entry = entry->next) {
            if (vnode_mount(entry->covered) != vnode_mount(source))
                continue;
            if (entry->peer_group) {
                error = ENOTSUP;
                break;
            }
            error = rd_bind_stage_child(p, tail, entry, alias, source,
                paths, prefix, path, ctx);
            if (*tail)
                tail = &(*tail)->next;
        }
    }
    kfree_data(paths, 2 * MAXPATHLEN);
    if (!error) {
        lck_mtx_lock(&view->lock);
        *tail = view->entries;
        view->entries = staged;
        staged = NULL;
        lck_mtx_unlock(&view->lock);
    }
out:
    while (staged) {
        struct rd_mntentry *entry = staged;
        staged = entry->next;
        rd_mntentry_release(entry);
    }
    rd_linux_mntns_release(&view->base);
    return error;
}
