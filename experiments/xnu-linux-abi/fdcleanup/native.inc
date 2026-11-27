/* Included after the native descriptor helpers and Linux launch helpers.
 * Supported Linux tasks have private native descriptor tables: neither the
 * ordinary fork nor shared-map spawn path shares a filedesc with its parent.
 * Reject multiple native threads rather than pretending to unshare a table. */
int rd_linux_close_range(proc_t p,uint32_t first,uint32_t last,uint32_t flags)
{
    if(first>last||(flags&~6U))return EINVAL;
    if(!rd_launch_single_thread(p))return ENOTSUP;
    proc_fdlock(p);
    uint32_t end=MIN(last,(uint32_t)(p->p_fd.fd_afterlast ? p->p_fd.fd_afterlast-1 : 0));
    bool empty=!p->p_fd.fd_afterlast||first>end;
    proc_fdunlock(p);
    if(empty)return 0;
    /* Preserve the existing epoll alias restriction, and avoid native guarded
     * descriptor exceptions. Preflight before changing any descriptor. */
    if(!(flags&4))for(uint32_t fd=first;fd<=end;fd++){
        if(rd_linux_epoll_close_alias(p,(int)fd))return ENOTSUP;
        proc_fdlock(p);struct fileproc *fp=fp_get_noref_locked(p,(int)fd);
        bool guarded=fp&&fp_isguarded(fp,GUARD_CLOSE);proc_fdunlock(p);
        if(guarded)return ENOTSUP;
    }
    for(uint32_t fd=first;fd<=end;fd++){
        if(flags&4){
            proc_fdlock(p);struct fileproc *fp=fp_get_noref_locked(p,(int)fd);
            if(fp)fp->fp_flags|=FP_CLOEXEC;
            proc_fdunlock(p);
        }else{
            /* Native close retires knotes, locks, fileproc and fileglob refs.
             * Linux close_range ignores individual descriptor close errors. */
            (void)close_nocancel(p,current_cached_proc_cred(p),(int)fd);
        }
    }
    return 0;
}
