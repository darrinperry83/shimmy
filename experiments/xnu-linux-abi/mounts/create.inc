int rd_linux_mknodat(proc_t, int, user_addr_t, mode_t);
int
rd_linux_mknodat(proc_t p, int fd, user_addr_t path, mode_t mode)
{
    enum vtype type;
    switch (mode & S_IFMT) {
    case 0:
    case S_IFREG:
        type = VREG;
        break;
    case S_IFIFO:
        type = VFIFO;
        break;
    case S_IFSOCK:
        type = VSOCK;
        break;
    case S_IFDIR:
    case S_IFCHR:
    case S_IFBLK:
        // The personality grants no CAP_MKNOD or access to the host device namespace.
        return EPERM;
    default:
        return EINVAL;
    }

    struct vnode_attr attr;
    VATTR_INIT(&attr);
    VATTR_SET(&attr, va_mode, (mode & ALLPERMS) & ~p->p_fd.fd_cmask);
    return rd_create_special(vfs_context_current(), path, &attr, fd, type);
}
