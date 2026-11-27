    /* Native vnode DAC execute denial can be EPERM. Linux access(2) reports
     * EACCES; preserve native MAC errors, which returned above this point. */
    if(os_atomic_load(&vfs_context_proc(ctx)->p_ladvflag,relaxed)&P_RDXNU_LINUX){
        if(error==EPERM)error=EACCES;
        if(!error&&(uflags&X_OK)&&vnode_isreg(vp)&&(vfs_flags(vnode_mount(vp))&MNT_NOEXEC))error=EACCES;
    }
	return error;
}
