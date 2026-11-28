/* Only non-mutating opens reach the descriptor's owner check. A denied
 * O_NOATIME request cannot create or truncate a file before it fails. */
int
rd_linux_open_noatime(int fd, user_addr_t path, int flags, int32_t *result)
{
    if (flags & (O_CREAT | O_TRUNC)) return ENOTSUP;
    struct nameidata *nd = kalloc_type(struct nameidata, Z_WAITOK);
    if (!nd) return ENOMEM;
    vfs_context_t ctx = vfs_context_current();
    struct vnode_attr attributes;
    VATTR_INIT(&attributes);
    VATTR_SET(&attributes, va_mode, 0);
    NDINIT(nd, LOOKUP, OP_OPEN, FOLLOW | AUDITVNPATH1, UIO_USERSPACE, path, ctx);
    int error = open1at(ctx, nd, flags, &attributes, rd_noatime_open_marker,
        NULL, result, fd, AUTH_OPEN_NOAUTHFD);
    kfree_type(struct nameidata, nd);
    return error;
}

bool
rd_linux_noatime_fd(proc_t p, int fd)
{
    struct fileproc *fp;
    if (fp_lookup(p, fd, &fp, 0)) return false;
    bool enabled = (fp->fp_glob->fg_lflags & FG_RDXNU_NOATIME) != 0;
    fp_drop(p, fd, fp, 0);
    return enabled;
}
