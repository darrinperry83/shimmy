static int rd_rt_uevent_writer(struct rd_rt_node *,vfs_context_t);
static int rd_rt_uevent_write(struct vnop_write_args *);

/* procfs control writes update policy atomically. Copy through a private uio
 * so a fault or rejected value cannot report completed bytes. */
static int
rd_rt_oom_writer(struct rd_rt_node *node, vfs_context_t ctx)
{
    int error = rd_rt_access(node->fs, ctx);
    if (error) return error;
    if (vfs_isrdonly(node->fs->mp)) return EROFS;
    proc_t target = rd_rt_target(node);
    if (!target) return ESRCH;
    bool self = target == current_proc();
    proc_rele(target);
    return self ? 0 : ENOTSUP;
}

static bool
rd_rt_oom_space(char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static int
rd_rt_oom_parse(const char *text, size_t size, int *score)
{
    while (size && rd_rt_oom_space(text[size - 1])) size--;
    while (size && rd_rt_oom_space(*text)) { text++; size--; }
    bool negative = size && *text == '-';
    if (size && (negative || *text == '+')) { text++; size--; }
    if (!size) return EINVAL;
    int value = 0;
    for (size_t i = 0; i < size; i++) {
        if (text[i] < '0' || text[i] > '9') return EINVAL;
        value = value * 10 + (text[i] - '0');
        if (value > 1000) return EINVAL;
    }
    *score = negative ? -value : value;
    return 0;
}

static int
rd_rt_write(struct vnop_write_args *ap)
{
    struct rd_rt_node *node = vnode_fsnode(ap->a_vp);
    if ((node->key == RD_SYS_CPU0_UEVENT || node->key == RD_SYS_NET_UEVENT)) return rd_rt_uevent_write(ap);
    if (node->key != RD_RT_OOM_SCORE_ADJ) return EROFS;
    int error = rd_rt_oom_writer(node, ap->a_context);
    if (error) return error;
    char text[32];
    user_ssize_t size = uio_resid(ap->a_uio);
    if (size <= 0 || (size_t)size > sizeof(text)) return EINVAL;
    uio_t copy = uio_duplicate(ap->a_uio);
    if (!copy) return ENOMEM;
    error = uiomove(text, (int)size, copy);
    uio_free(copy);
    int score;
    if (!error) error = rd_rt_oom_parse(text, (size_t)size, &score);
    if (error) return error;
    /* Use the current credential, even when the fd was opened before setuid. */
    proc_t p = current_proc();
    kauth_cred_t cred = kauth_cred_proc_ref(p);
    bool privileged = kauth_cred_issuser(cred);
    kauth_cred_unref(&cred);
    error = rd_linux_oom_set_current(p, score, privileged);
    if (!error) uio_update(ap->a_uio, (user_size_t)size);
    return error;
}

static int
rd_rt_setattr(struct vnop_setattr_args *ap)
{
    struct rd_rt_node *node = vnode_fsnode(ap->a_vp);
    struct vnode_attr *va = ap->a_vap;
    /* O_TRUNC on an existing proc control has no content or policy to erase. */
    struct vnode_attr truncate = {};
    VATTR_SET_ACTIVE(&truncate, va_data_size);
    if (va->va_active != truncate.va_active || va->va_data_size != 0) return ENOTSUP;
    int error;
    if (node->key == RD_RT_OOM_SCORE_ADJ) error = rd_rt_oom_writer(node, ap->a_context);
    else if ((node->key == RD_SYS_CPU0_UEVENT || node->key == RD_SYS_NET_UEVENT)) error = rd_rt_uevent_writer(node, ap->a_context);
    else return ENOTSUP;
    if (!error) VATTR_SET_SUPPORTED(va, va_data_size);
    return error;
}
