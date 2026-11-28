#define RD_LINUX_UTIME_NOW  0x3fffffffL
#define RD_LINUX_UTIME_OMIT 0x3ffffffeL

static int
rd_linux_utimens_fd(vfs_context_t ctx, int fd, const struct timespec ts[2],
    bool current, unsigned fields)
{
    vnode_t vp;
    AUDIT_ARG(fd, fd);
    int error = file_vnode(fd, &vp);
    if (error) {
        return error == ENOTSUP ? EINVAL : error;
    }
    error = vnode_getwithref(vp);
    if (!error) {
#if CONFIG_FILE_LEASES
        vnode_breakdirlease(vp, true, O_WRONLY);
#endif
        error = setutimes_fields(ctx, vp, ts, current, fields);
        vnode_put(vp);
    }
    file_drop(fd);
    return error;
}

int rd_linux_utimensat(int, user_addr_t, user_addr_t, uint32_t);
int
rd_linux_utimensat(int fd, user_addr_t path, user_addr_t times, uint32_t flags)
{
    struct timespec ts[2];
    bool current = times == USER_ADDR_NULL;
    unsigned fields = RD_UTIME_ACCESS | RD_UTIME_MODIFY;
    int error;
    if (times) {
        // The Linux arm64 ABI and this XNU kernel both use two signed 64-bit fields.
        error = copyin(times, ts, sizeof(ts));
        if (error) {
            return error;
        }
        if (ts[0].tv_nsec == RD_LINUX_UTIME_OMIT && ts[1].tv_nsec == RD_LINUX_UTIME_OMIT) {
            return 0;
        }
        current = ts[0].tv_nsec == RD_LINUX_UTIME_NOW && ts[1].tv_nsec == RD_LINUX_UTIME_NOW;
    }
    if (flags & ~(0x100U | 0x1000U)) {
        return EINVAL;
    }
    if (current) {
        nanotime(&ts[0]);
        ts[1] = ts[0];
    } else {
        for (unsigned i = 0; i < 2; i++) {
            long nsec = ts[i].tv_nsec;
            if (nsec == RD_LINUX_UTIME_OMIT) {
                fields &= ~(i == 0 ? RD_UTIME_ACCESS : RD_UTIME_MODIFY);
            } else if (nsec == RD_LINUX_UTIME_NOW) {
                nanotime(&ts[i]);
            } else if (nsec < 0 || nsec >= NSEC_PER_SEC) {
                return EINVAL;
            }
        }
    }

    vfs_context_t ctx = vfs_context_current();
    if (path == USER_ADDR_NULL && fd != AT_FDCWD) {
        return flags ? EINVAL : rd_linux_utimens_fd(ctx, fd, ts, current, fields);
    }
    enum uio_seg segment = UIO_USERSPACE;
    if (flags & 0x1000U) {
        char first = '\0';
        if (path) {
            error = copyin(path, &first, sizeof(first));
            if (error) {
                return error;
            }
        }
        if (!first) {
            if (fd != AT_FDCWD) {
                return rd_linux_utimens_fd(ctx, fd, ts, current, fields);
            }
            path = CAST_USER_ADDR_T(".");
            segment = UIO_SYSSPACE;
        }
    }

    uint32_t lookup = (flags & 0x100U) ? NOFOLLOW : FOLLOW;
#if CONFIG_FILE_LEASES
    lookup |= WANTPARENT;
#endif
    struct nameidata nd;
    NDINIT(&nd, LOOKUP, OP_SETATTR, lookup | AUDITVNPATH1, segment, path, ctx);
    error = nameiat(&nd, fd);
    if (error) {
        return error;
    }
#if CONFIG_FILE_LEASES
    vnode_breakdirlease(nd.ni_dvp, false, O_WRONLY);
#endif
    error = setutimes_fields(ctx, nd.ni_vp, ts, current, fields);
#if CONFIG_FILE_LEASES
    vnode_put(nd.ni_dvp);
#endif
    nameidone(&nd);
    vnode_put(nd.ni_vp);
    return error;
}

int rd_linux_fsync(proc_t, int, bool);
int
rd_linux_fsync(proc_t p, int fd, bool data_only)
{
    struct fsync_args args = {.fd = fd};
    return fsync_common(p, &args, data_only ? MNT_DWAIT : MNT_WAIT);
}
