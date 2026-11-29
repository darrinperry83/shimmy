"""Descriptor-based Linux mount contexts backed by detached native mounts."""
from pathlib import Path
from elf_prepare import replace_once
HERE = Path(__file__).resolve().parent

def overlay(root, edits):
    def read(relative):
        path = root / relative
        before, data = edits.get(path, (None, None))
        if data is None:
            before = data = path.read_bytes()
        return path, before, data.decode()
    path, before, text = read('bsd/kern/rdxnu_linux_exec.h')
    text = replace_once(text, 'bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);',
        (HERE/'mountapi/dispatch.inc').read_text()+'\nbool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);')
    text = replace_once(text, '    else if(nr==158||nr==159)',
        '    else if(nr==428||nr==429||nr==430||nr==431||nr==432||nr==442)value=rd_linux_mountapi_dispatch(p,state,nr);\n    else if(nr==158||nr==159)')
    text = replace_once(text, 'static int64_t rd_linux_mountapi_dispatch(',
        'int rd_linux_unshare_mounts(proc_t);\nstatic int64_t rd_linux_mountapi_dispatch(')
    text = replace_once(text, 'int error=rd_linux_unshare(p,get_saved_state_reg(state,0));',
        'uint64_t flags=get_saved_state_reg(state,0);int error=flags==0x20000?rd_linux_unshare_mounts(p):rd_linux_unshare(p,flags);')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/sys/file_internal.h')
    text = replace_once(text, 'DTYPE_RDXNU_PIDFD = 17', 'DTYPE_RDXNU_PIDFD = 17,\n\tDTYPE_RDXNU_FSOPEN = 18')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/vfs/vfs_syscalls.c')
    # Keep the native exported ABI. Detached mounts use its ordinary vnode
    # drain and busy checks, without disconnecting an unrelated anchor vnode
    # or removing a mount which was never in the global mount list.
    text = replace_once(text, 'int\ndounmount(struct mount *mp, int flags, int withref, vfs_context_t ctx)\n{', '''static int rd_dounmount(struct mount *,int,int,vfs_context_t,bool);
int
dounmount(struct mount *mp,int flags,int withref,vfs_context_t ctx)
{return rd_dounmount(mp,flags,withref,ctx,false);}
static int
rd_dounmount(struct mount *mp,int flags,int withref,vfs_context_t ctx,bool detached)
{''')
    text = replace_once(text, 'static int rd_dounmount(struct mount *,int,int,vfs_context_t,bool);',
        'bool rd_linux_mount_detached(proc_t,mount_t);\nstatic bool rd_linux_mount_unpublished(mount_t);\nstatic int rd_dounmount(struct mount *,int,int,vfs_context_t,bool);')
    start = text.index('rd_dounmount(struct mount *mp,int flags,int withref,vfs_context_t ctx,bool detached)\n{')
    end = text.index('\n/*\n * Unmount any mounts', start)
    body = text[start:end]
    body = replace_once(body, '\tmount_lock(mp);\n\n\t/*\n\t * If already an unmount', '''\tmount_lock(mp);
    /* Private cleanup owns an unpublished mount. A public unmount through
     * an old directory fd must not remove its already-unlisted mount twice. */
    if(!detached&&rd_linux_mount_unpublished(mp)){
        if(withref)mount_drop(mp,1);mount_unlock(mp);return EINVAL;
    }
\t/*
\t * If already an unmount''')
    for old, new in (
        ('if (!(flags & MNT_FORCE)) {', 'if (!detached && !rd_linux_mount_unpublished(mp) && !(flags & MNT_FORCE)) {'),
        ('IOBSDMountChange(mp, kIOMountChangeUnmount);', 'if(!detached)IOBSDMountChange(mp, kIOMountChangeUnmount);'),
        ('\tmount_list_remove(mp);', '\tif(!detached)mount_list_remove(mp);'),
        ('if ((coveredvp = mp->mnt_vnodecovered) != NULLVP) {', 'if (!detached && (coveredvp = mp->mnt_vnodecovered) != NULLVP) {'),
        ('} else if (mp->mnt_flag & MNT_ROOTFS) {', '} else if (detached || (mp->mnt_flag & MNT_ROOTFS)) {'),
    ):
        body = replace_once(body, old, new)
    text = text[:start]+body+text[end:]
    text = replace_once(text, '#include "rdxnu_linux_statfs.h"',
        '#include "rdxnu_linux_statfs.h"\nuint32_t rd_linux_mntview_restrictions(proc_t,mount_t);'
        '\nstatic void rd_bind_statfs_identity(mount_t, struct statfs64 *);')
    for stats in ('sfsp', '&sfs'):
        original = (f'error = (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)'
                    f'?rd_linux_statfs_copyout({stats},uap->buf):copyout(')
        # Each statfs entry point holds an iocount on a vnode of this mount.
        text = replace_once(text, original,
            f'if (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX) {{\n'
            f'        rd_bind_statfs_identity(mp, {stats});\n'
            f'        ({stats})->f_flags|=rd_linux_mntview_restrictions(p,mp);\n'
            f'    }}\n    '+original)
    edits[path] = before, (text+'\n'+(HERE/'mountapi/bind.inc').read_text()+'\n'+
                          (HERE/'mountapi/namespace.inc').read_text()+'\n'+
                          (HERE/'mountapi/native.inc').read_text()+'\n'+
                          (HERE/'mountapi/tree.inc').read_text()).encode()
    path, before, text = read('bsd/kern/kern_mman.c')
    text = replace_once(text, 'int\nmmap(proc_t p, struct mmap_args *uap, user_addr_t *retval)',
        'int rd_linux_bind_mmap_backing(proc_t, vnode_t, vnode_t *, uint32_t *);\n\n'
        'int\nmmap(proc_t p, struct mmap_args *uap, user_addr_t *retval)')
    anchor = '\t\t\terror = VNOP_MMAP_CHECK(vp, (flags & MAP_PRIVATE) ?'
    text = replace_once(text, anchor, '''            if (os_atomic_load(&p->p_ladvflag, relaxed) & P_RDXNU_LINUX) {
                vnode_t backing = NULLVP;
                uint32_t restrictions = 0;
                error = rd_linux_bind_mmap_backing(p, vp, &backing, &restrictions);
                if (!error && backing) {
                    if (restrictions & MNT_NOEXEC) {
                        maxprot &= ~VM_PROT_EXECUTE;
                        if (prot & PROT_EXEC)
                            error = EPERM;
                    }
                    /* Shared write mappings need per-attachment accounting
                     * through remount, unmap and descriptor close. */
                    if (!error && (flags & MAP_SHARED)) {
                        if (prot & PROT_WRITE)
                            error = (restrictions & MNT_RDONLY) ? EROFS : ENOTSUP;
                        maxprot &= ~VM_PROT_WRITE;
                    }
                    if (!error) {
                        vnode_put(vp);
                        vp = backing;
                        handle = (void *)vp;
                    } else {
                        vnode_put(backing);
                    }
                }
                if (error) {
                    vnode_put(vp);
                    goto bad;
                }
            }
'''+anchor)
    edits[path] = before, text.encode()
    # Keep Apple's public bindfs registration at its stock configuration.
    # The Linux-only backend needs the vnode helpers on macOS as well.
    path, before, text = read('bsd/conf/files')
    for source in ('bind_subr.c', 'bind_vnops.c'):
        text = replace_once(text, f'bsd/miscfs/bindfs/{source:18}optional bindfs',
            f'bsd/miscfs/bindfs/{source:18}standard')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/miscfs/bindfs/bind_subr.c')
    text = replace_once(text, 'int\nbind_getnewvnode(', 'extern vop_t *rd_bind_vnode_ops;\n\nint\nbind_getnewvnode(')
    text = replace_once(text, '\tvnfs_param.vnfs_vops       = bindfs_vnodeop_p;',
        '\tbool rd_bind = !strcmp(vfs_statfs(mp)->f_fstypename, "rdbindfs");\n'
        '\tvnfs_param.vnfs_vops       = rd_bind ? rd_bind_vnode_ops : bindfs_vnodeop_p;')
    text = replace_once(text, '\tvnfs_param.vnfs_flags      = VNFS_ADDFSREF;',
        '\tvnfs_param.vnfs_flags      = VNFS_ADDFSREF | (rd_bind ? VNFS_CANTCACHE : 0);')
    text = replace_once(text, '\tvnfs_param.vnfs_rdev       = 0;',
        '\tvnfs_param.vnfs_rdev       = rd_bind && type == VCHR ? vnode_specrdev(lowervp) : 0;')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/miscfs/bindfs/bind_vnops.c')
    edits[path] = before, (text+'\n'+(HERE/'mountapi/bind-vnodes.inc').read_text()).encode()
    path, before, text = read('bsd/vfs/vfs_vnops.c')
    text = replace_once(text, 'int\nvn_stat_noauth(',
        'void rd_linux_bind_stat_device(vnode_t, dev_t *);\nint\nvn_stat_noauth(')
    text = replace_once(text, '\t\tsb64->st_dev = va.va_fsid;',
        '\t\tsb64->st_dev = va.va_fsid;\n'
        '\t\tproc_t rd_proc = vfs_context_proc(ctx);\n'
        '\t\tif (rd_proc && (os_atomic_load(&rd_proc->p_ladvflag, relaxed) & P_RDXNU_LINUX))\n'
        '\t\t\trd_linux_bind_stat_device(vp, &sb64->st_dev);')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/vfs/vfs_lookup.c')
    text = replace_once(text, 'int rd_linux_procfd_resolve(',
                        'bool rd_linux_mount_detached(proc_t,mount_t);\n'
                        'bool rd_linux_has_mount_view(proc_t);\n'
                        'uint64_t rd_linux_mount_view_generation(proc_t);\n'
                        'int rd_linux_mount_view_issubdir(proc_t,vnode_t,vnode_t,vfs_context_t);\n'
                        'int rd_linux_mount_view_parent(proc_t,mount_t,uint64_t,vnode_t *);\n'
                        'bool rd_linux_mount_is_owned(mount_t);\n'
                        'mount_t rd_linux_mntview_cross(proc_t,vnode_t);\nint rd_linux_procfd_resolve(')
    start=text.index('\nlookup_traverse_mountpoints(struct nameidata')
    end=text.index('\n/*',start+1)
    body=text[start:end]
    body=replace_once(body, '\tif (dp->v_type != VDIR || cnp->cn_flags & NOCROSSMOUNT) {',
        '\tproc_t rd_proc=vfs_context_proc(ctx);\n\tbool rd_private=rd_linux_has_mount_view(rd_proc);\n'
        '\tif ((!rd_private && dp->v_type != VDIR) || cnp->cn_flags & NOCROSSMOUNT) {')
    body=replace_once(body, '\t\tif (dp->v_type != VDIR) {',
        '\t\tif (!rd_view_mount && dp->v_type != VDIR) {')
    body=replace_once(body, '''\twhile (dp->v_mountedhere) {
\t\tvnode_lock_spin(dp);
\t\tif ((mp = dp->v_mountedhere)) {
\t\t\tmp->mnt_crossref++;
\t\t\tvnode_unlock(dp);
\t\t} else {
\t\t\tvnode_unlock(dp);
\t\t\tbreak;
\t\t}''','''\twhile (rd_private || dp->v_mountedhere) {
        bool rd_view_mount=rd_private&&(mp=rd_linux_mntview_cross(rd_proc,dp));
        if(!rd_view_mount){
            if(dp->v_type!=VDIR)break;
            vnode_lock_spin(dp);
            mp=dp->v_mountedhere;
            if(mp)mp->mnt_crossref++;
            vnode_unlock(dp);
            if(!mp)break;
            if(rd_private&&rd_linux_mount_is_owned(mp)){
                mount_dropcrossref(mp,dp,0);
                break;
            }
        }''')
    body=body.replace('mount_dropcrossref(mp, dp, 0);',
        'if(rd_view_mount)mount_drop(mp,0);else mount_dropcrossref(mp, dp, 0);')
    body=replace_once(body,'\tif (depth) {','\tif (depth && !rd_private) {')
    text=text[:start]+body+text[end:]
    text = replace_once(text, '\tif ((cnp->cn_flags & ISDOTDOT)) {', '''\tif ((cnp->cn_flags & ISDOTDOT)) {
        proc_t rd_proc=vfs_context_proc(ctx);
        uint64_t rd_generation=rd_linux_mount_view_generation(rd_proc);
        bool rd_detached=(os_atomic_load(&rd_proc->p_ladvflag,relaxed)&P_RDXNU_LINUX)&&rd_linux_mount_detached(rd_proc,dp->v_mount);''')
    text = replace_once(text, '\t\t\tsdir_error = vnode_issubdir(dp, ndp->ni_rootdir,\n\t\t\t    &is_subdir, vfs_context_kernel());',
        '''        if (rd_generation) {
                is_subdir = rd_linux_mount_view_issubdir(rd_proc, dp, ndp->ni_rootdir, ctx) == 0;
                sdir_error = 0;
            } else {
                sdir_error = vnode_issubdir(dp, ndp->ni_rootdir, &is_subdir, vfs_context_kernel());
            }''')
    anchor='''\t\t\tif ((ndp->ni_flag & NAMEI_RESOLVE_BENEATH) && (cnp->cn_flags & ISDOTDOT) && (dp->v_mount->mnt_vnodecovered == ndp->ni_usedvp)) {
\t\t\t\t/* Ensure ".." doesn't escape after mount point traversal */
\t\t\t\terror = ENOTCAPABLE;
\t\t\t\tgoto bad;
\t\t\t}
\t\t\ttdp = dp;
\t\t\tdp = tdp->v_mount->mnt_vnodecovered;

\t\t\tif ((vnode_getwithref(dp))) {
\t\t\t\tvnode_put(tdp);
\t\t\t\tdp = NULLVP;
\t\t\t\terror = ENOENT;
\t\t\t\tgoto bad;
\t\t\t}'''
    text=replace_once(text,anchor,'''            if (rd_generation) {
                tdp = dp;
                error = rd_linux_mount_view_parent(rd_proc, tdp->v_mount, rd_generation, &dp);
                if (error) {
                    vnode_put(tdp);
                    dp = NULLVP;
                    goto bad;
                }
                if ((ndp->ni_flag & NAMEI_RESOLVE_BENEATH) && dp == ndp->ni_usedvp) {
                    vnode_put(tdp);
                    error = ENOTCAPABLE;
                    goto bad;
                }
            } else {
'''+anchor+'''
            }''')
    # Keep BENEATH/NODOTDOT prohibitions first. Detached roots have no namespace
    # parent: neither the metadata anchor nor the caller's chroot is '..'.
    anchor = '\t\tif (ndp->ni_rootdir && (ndp->ni_rootdir != rootvnode) &&\n\t\t    dp != ndp->ni_rootdir) {'
    text = replace_once(text, anchor, '''        if(rd_detached && vnode_isvroot(dp)){
            ndp->ni_dvp=dp;ndp->ni_vp=dp;
            if(vnode_get(dp)){error=ENOENT;goto bad;}
            atroot=1;goto returned_from_lookup_path;
        }
\t\tif (!rd_detached && ndp->ni_rootdir && (ndp->ni_rootdir != rootvnode) &&
\t\t    dp != ndp->ni_rootdir) {''')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/vfs/vfs_cache.c')
    start=text.index('int\nbuild_path_with_parent(vnode_t first_vp')
    end=text.index('\nint\nbuild_path(vnode_t first_vp',start)
    body=text[start:end]
    body=replace_once(body, 'int\nbuild_path_with_parent(', 'static int\nrd_build_path(')
    body=replace_once(body, 'int flags, vfs_context_t ctx)', 'int flags, vfs_context_t ctx,\n    const void *entries, vnode_t view_root)')
    body=replace_once(body, 'proc_root_dir_vp = vfs_context_proc(ctx)->p_fd.fd_rdir;',
        'proc_root_dir_vp = view_root ? view_root : vfs_context_proc(ctx)->p_fd.fd_rdir;')
    body=replace_once(body, 'vp = vp->v_mount->mnt_vnodecovered;',
        'vp = entries ? rd_mntview_path_parent(entries, vp->v_mount) : vp->v_mount->mnt_vnodecovered;')
    body=replace_once(body, 'tvp = tvp->v_mount->mnt_vnodecovered;',
        'tvp = entries ? rd_mntview_path_parent(entries, tvp->v_mount) : tvp->v_mount->mnt_vnodecovered;')
    text=text[:start]+'''vnode_t rd_mntview_path_parent(const void *,mount_t);
'''+body+'''
int
build_path_with_parent(vnode_t first_vp, vnode_t parent_vp, char *buff, int buflen,
    int *outlen, size_t *mntpt_outlen, int flags, vfs_context_t ctx)
{
    return rd_build_path(first_vp, parent_vp, buff, buflen, outlen, mntpt_outlen,
        flags, ctx, NULL, NULLVP);
}

int
rd_build_path_in_mount_view(vnode_t vp, char *path, int capacity, int *length,
    vfs_context_t ctx, const void *entries, vnode_t root)
{
    return rd_build_path(vp, NULLVP, path, capacity, length, NULL, 0, ctx,
        entries, root);
}
'''+text[end:]
    anchor = 'int\ncache_lookup_path(struct nameidata *ndp, struct componentname *cnp, vnode_t dp,\n    vfs_context_t ctx, int *dp_authorized, vnode_t last_dp)\n{'
    text = replace_once(text, anchor, '''bool rd_linux_mount_detached(proc_t,mount_t);
bool rd_linux_has_mount_view(proc_t);
'''+anchor+'''
    /* Snapshot only dotdot-capable paths before entering the name-cache
     * lock/SMR section. Never take the mount metadata mutex inside it. An
     * unpublished mount can become attached; slow lookup rechecks its state.
     * Crossing into another mount also defers dotdot to that native path. */
    proc_t rd_proc=vfs_context_proc(ctx);
    bool rd_mount_view=rd_linux_has_mount_view(rd_proc);
    bool rd_dotdot=false;
    if(os_atomic_load(&rd_proc->p_ladvflag,relaxed)&P_RDXNU_LINUX)
        for(const char *rd_scan=cnp->cn_nameptr;*rd_scan;rd_scan++)
            if(rd_scan[0]=='.'&&rd_scan[1]=='.'){rd_dotdot=true;break;}
    mount_t rd_start_mp=dp->v_mount;
    bool rd_private=rd_dotdot&&rd_linux_mount_detached(rd_proc,rd_start_mp);
''')
    text = replace_once(text, '\t\t\tif (cnp->cn_flags & ISDOTDOT) {', '''\t\t\tif (cnp->cn_flags & ISDOTDOT) {
                if(rd_mount_view||(rd_dotdot&&(rd_private||dp->v_mount!=rd_start_mp)))break;''')
    text=replace_once(text,'\t\tif ((locked || can_check_v_mountedhere(vp)) &&',
        '\t\tif(rd_mount_view)break;\n\t\tif ((locked || can_check_v_mountedhere(vp)) &&')
    edits[path] = before, text.encode()
    path, before, text = read('bsd/vfs/vfs_subr.c')
    text = replace_once(text, 'int\nvnode_authorize(vnode_t vp,',
        'uint32_t rd_linux_mntview_restrictions(proc_t,mount_t);\n\nint\nvnode_authorize(vnode_t vp,')
    text = replace_once(text, '(vp->v_mount->mnt_flag & MNT_RDONLY) &&\n\t    ((vp->v_type == VREG)',
        '((vp->v_mount->mnt_flag & MNT_RDONLY) || (rd_linux_mntview_restrictions(vfs_context_proc(ctx),vp->v_mount)&MNT_RDONLY)) &&\n\t    ((vp->v_type == VREG)')
    text = replace_once(text, '(vp->v_mount->mnt_flag & MNT_NOEXEC)) {',
        '((vp->v_mount->mnt_flag | rd_linux_mntview_restrictions(vfs_context_proc(ctx),vp->v_mount)) & MNT_NOEXEC)) {')
    edits[path] = before, text.encode()
    return edits
