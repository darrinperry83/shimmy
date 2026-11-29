"""Native mount observation and real Apple tmpfs; no synthetic mount success."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent


def overlay(root,edits):
    root=Path(root)
    header=root/'bsd/vfs/rdxnu_linux_procstat.h'
    if header.exists():raise ValueError(f'refusing to replace {header}')
    edits[header]=(None,(HERE/'mounts/procstat.inc').read_bytes())
    path=root/'bsd/kern/proc_info.c'
    before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
    data+=b'\nint rd_linux_proc_snapshot(proc_t p,struct proc_bsdinfo *bsd,struct proc_taskinfo *task)\n{\n    int error=proc_pidbsdinfo(p,bsd,0);\n    proc_lock(p);strlcpy(bsd->pbi_comm,p->p_comm,sizeof(bsd->pbi_comm));proc_unlock(p);\n    if(!error&&proc_task(p)!=TASK_NULL)error=proc_pidtaskinfo(p,task);\n    return error;\n}\n'
    edits[path]=(before,data)
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
    s=replace_once(s,'    case EINVAL: return 22;',
        '    case ERANGE: return 34; case ENOTTY: return 25; case EDEADLK: return 35; case ENOLCK: return 37;\n    case EBUSY: return 16; case EXDEV: return 18; case EMLINK: return 31; case ENOTEMPTY: return 39;\n'
        '    case EINVAL: return 22;')
    s=replace_once(s,'    if(flags&0x6000)return -95;', '    if((flags&0x6000)==0x2000)return -95;')
    s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'mounts/paths.inc').read_text()+'\n'+(HERE/'mounts/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
    s=replace_once(s,'    else if (nr == 291) value=rd_linux_statx(p,state);',
        '    else if(nr==161||nr==162){int error=rd_linux_set_uts_name(p,get_saved_state_reg(state,0),(int)get_saved_state_reg(state,1),nr==162);value=error?-rd_linux_errno(error):0;}\n    else if(nr==268){int error=rd_linux_setns(p,(int)get_saved_state_reg(state,0),(int)get_saved_state_reg(state,1));value=error?-rd_linux_errno(error):0;}\n    else if (nr == 291) value=rd_linux_statx(p,state);')
    s=replace_once(s,'    else if (nr == 291) value=rd_linux_statx(p,state);',
        '    else if(nr==29){int e=rd_linux_terminal_ioctl(p,(int)get_saved_state_reg(state,0),(uint32_t)get_saved_state_reg(state,1),get_saved_state_reg(state,2));value=e?-rd_linux_errno(e):0;}\n    else if((nr==25&&((get_saved_state_reg(state,1)>=5&&get_saved_state_reg(state,1)<=7)||(get_saved_state_reg(state,1)>=36&&get_saved_state_reg(state,1)<=38)))||nr==32||nr==33||nr==34||nr==36||nr==37||nr==38||nr==49||nr==50||nr==51||(nr>=52&&nr<=55)||nr==82||nr==83||nr==88||nr==102||nr==103||nr==276||nr==452)value=rd_linux_mount_paths(p,state,nr);\n    else if(nr==179||nr==148||nr==150||nr==169||nr==72||nr==17||nr==35||nr==39||nr==40||nr==43||nr==44||nr==46||nr==47||nr==61)value=rd_linux_mount_dispatch(p,state,nr);\n    else if (nr == 291) value=rd_linux_statx(p,state);')
    s=replace_once(s,'    else if((nr==25&&((get_saved_state_reg(state,1)>=5',
        '    else if(nr==25&&get_saved_state_reg(state,1)==1027)value=rd_linux_mount_paths(p,state,nr);\n'
        '    else if((nr==25&&((get_saved_state_reg(state,1)>=5')
    # MAP_STACK is a Linux hint, not Darwin's similarly numbered flag.
    s=replace_once(s,'if ((flags & ~0x1832ULL) || !(flags & 2)) return -95;',
        'if ((flags & ~0x21833ULL) || ((flags & 3)!=1 && (flags & 3)!=2) || ((flags & 1)&&(flags & 0x20))) return -95;')
    s=replace_once(s,'args.flags = MAP_PRIVATE;', 'args.flags = (flags & 1) ? MAP_SHARED : MAP_PRIVATE;')
    s=replace_once(s,'    set_saved_state_reg(state, 0, (uint64_t)value);',
        '    if(value==-38||value==-95||(value<0&&(nr==21||nr==29||nr==33||nr==79||nr==80||nr==39||nr==40||(nr>=428&&nr<=442)))){\n'
        '        uint64_t flags=0;\n'
        '        if(nr==39)flags=(uint32_t)get_saved_state_reg(state,1); /* umount2 */\n'
        '        else if(nr==40)flags=get_saved_state_reg(state,3); /* mount */\n'
        '        else if(nr==442)flags=(uint32_t)get_saved_state_reg(state,2); /* mount_setattr lookup */\n'
        '        rd_linux_mount_error(p,nr,value,flags);\n'
        '    }\n    set_saved_state_reg(state, 0, (uint64_t)value);')
    edits[path]=(before,s.encode())
    for relative in ('bsd/kern/kern_descrip.c','bsd/vfs/vfs_syscalls.c'):
        path=root/relative;before,data=edits[path];s=data.decode()
        s=s.replace('uint64_t rd_linux_mount_id=0;', 'uint64_t rd_linux_mount_id=0;bool rd_linux_mount_root=false;')
        s=s.replace('rd_linux_statx_copyout(&source.sb64, ub, rd_linux_mount_id)', 'rd_linux_statx_copyout(&source.sb64, ub, rd_linux_mount_id, rd_linux_mount_root)')
        if relative.startswith('bsd/kern'):
            s=replace_once(s,'bool\nfg_sendable(struct fileglob *fg)', '''int
rd_linux_dupfd_query(proc_t p,int first,int second,int32_t *result)
{
    proc_fdlock(p);
    struct fileproc *a=fp_get_noref_locked(p,first);
    struct fileproc *b=fp_get_noref_locked(p,second);
    if(a&&b)*result=a->fp_glob==b->fp_glob;
    proc_fdunlock(p);
    return a&&b?0:EBADF;
}

bool
fg_sendable(struct fileglob *fg)''')
            start=s.index('int\nsys_fcntl_nocancel(')
            first_lock=s.index('\n\tcase F_SETLKWTIMEOUT:',start)
            last_lock=s.index('\n\tcase F_PREALLOCATE:',first_lock)
            locks=s[first_lock:last_lock]
            check='if (fp->f_type != DTYPE_VNODE) {'
            if locks.count(check)!=2:raise ValueError('native record-lock descriptor checks changed')
            locks=locks.replace(check, 'if (fp->f_type != DTYPE_VNODE || (linux_lock && rd_linux_path_fileglob(fp->fp_glob))) {')
            copy='error = copyin(argp, (caddr_t)&fl, sizeof(fl));'
            if locks.count(copy)!=2:raise ValueError('native record-lock argument copies changed')
            locks=locks.replace(copy,'error = linux_lock ? rd_flock_copyin(argp, cmd, &fl) : copyin(argp, (caddr_t)&fl, sizeof(fl));')
            locks=replace_once(locks,'error = copyout((caddr_t)&fl, argp, sizeof(fl));',
                'error = linux_lock ? rd_flock_copyout(p, &fl, argp) : copyout((caddr_t)&fl, argp, sizeof(fl));')
            record_lock=(HERE/'mounts/record_lock.inc').read_text()
            header='int\nsys_fcntl_nocancel(proc_t p, struct fcntl_nocancel_args *uap, int32_t *retval)'
            wrapper=('bool rd_linux_path_fileglob(struct fileglob *);\n'
                'static int rd_fcntl(proc_t, struct fcntl_nocancel_args *, int32_t *, bool);\n'+record_lock+'\n'+header+
                '\n{\n    return rd_fcntl(p, uap, retval, false);\n}\n\n'
                'static int\nrd_fcntl(proc_t p, struct fcntl_nocancel_args *uap, int32_t *retval, bool linux_lock)')
            s=s[:start]+replace_once(s[start:first_lock],header,wrapper)+locks+s[last_lock:]
            s=replace_once(s,'int\nsys_flock(', 'bool rd_linux_path_fileglob(struct fileglob *);\nint\nsys_flock(')
            a=s.index('sys_flock(proc_t p,');b=s.index('\n/*',a)
            segment=s[a:b]
            segment=replace_once(segment,'\tif ((error = vnode_getwithref(vp))) {', '    if(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX){\n        int op=how&~LOCK_NB;\n        if(rd_linux_path_fileglob(fp->fp_glob))error=EBADF;\n        else if(op!=LOCK_SH&&op!=LOCK_EX&&op!=LOCK_UN)error=EINVAL;\n        if(error)goto out1;\n    }\n\tif ((error = vnode_getwithref(vp))) {')
            s=s[:a]+segment+s[b:]
            s=replace_once(s,'if(isstat64==2)rd_linux_mount_id=vfs_mount_id(vnode_mount((vnode_t)data))+1;',
                'if(isstat64==2){rd_linux_mount_id=vfs_mount_id(vnode_mount((vnode_t)data))+1;rd_linux_mount_root=vnode_isvroot((vnode_t)data);}')
        else:
            a=s.index('static int\nsetutimes(')
            b=s.index('\n/*',a)
            timestamps=s[a:b]
            timestamps=replace_once(timestamps,
                'setutimes(vfs_context_t ctx, vnode_t vp, const struct timespec *ts,\n    int nullflag)',
                'setutimes_fields(vfs_context_t ctx, vnode_t vp, const struct timespec *ts,\n    int nullflag, unsigned fields)')
            timestamps=replace_once(timestamps,
                '\tVATTR_SET(&va, va_access_time, ts[0]);\n\tVATTR_SET(&va, va_modify_time, ts[1]);',
                '    if (fields & RD_UTIME_ACCESS) {\n        VATTR_SET(&va, va_access_time, ts[0]);\n    }\n    if (fields & RD_UTIME_MODIFY) {\n        VATTR_SET(&va, va_modify_time, ts[1]);\n    }')
            timestamps=replace_once(timestamps,
                '\terror = mac_vnode_check_setutimes(ctx, vp, ts[0], ts[1]);',
                '    struct timespec policy_times[2] = {ts[0], ts[1]};\n    if (fields != (RD_UTIME_ACCESS | RD_UTIME_MODIFY)) {\n        struct vnode_attr previous;\n        VATTR_INIT(&previous);\n        if (!(fields & RD_UTIME_ACCESS)) {\n            VATTR_WANTED(&previous, va_access_time);\n        }\n        if (!(fields & RD_UTIME_MODIFY)) {\n            VATTR_WANTED(&previous, va_modify_time);\n        }\n        error = vnode_getattr(vp, &previous, ctx);\n        if (error) {\n            goto out;\n        }\n        if (VATTR_IS_SUPPORTED(&previous, va_access_time)) {\n            policy_times[0] = previous.va_access_time;\n        }\n        if (VATTR_IS_SUPPORTED(&previous, va_modify_time)) {\n            policy_times[1] = previous.va_modify_time;\n        }\n    }\n    error = mac_vnode_check_setutimes(ctx, vp, policy_times[0], policy_times[1]);')
            timestamps=replace_once(timestamps,
                'mac_vnode_notify_setutimes(ctx, vp, ts[0], ts[1]);',
                'mac_vnode_notify_setutimes(ctx, vp, policy_times[0], policy_times[1]);')
            s=(s[:a]+'enum { RD_UTIME_ACCESS = 1, RD_UTIME_MODIFY = 2 };\n\n'+timestamps+
                '\nstatic int\nsetutimes(vfs_context_t ctx, vnode_t vp, const struct timespec *ts, int nullflag)\n'
                '{\n    return setutimes_fields(ctx, vp, ts, nullflag, RD_UTIME_ACCESS | RD_UTIME_MODIFY);\n}\n'+s[b:])
            a=s.index('static int\nfsync_common(')
            b=s.index('\n/*',a)
            flush=s[a:b]
            flush=replace_once(flush,'\tif ((error = vnode_getwithref(vp))) {',
                '    if ((os_atomic_load(&p->p_ladvflag, relaxed) & P_RDXNU_LINUX) && rd_linux_path_fileglob(fp->fp_glob)) {\n'
                '        file_drop(uap->fd);\n        return EBADF;\n    }\n\tif ((error = vnode_getwithref(vp))) {')
            s=s[:a]+'bool rd_linux_path_fileglob(struct fileglob *);\n\n'+flush+s[b:]
            a=s.index('static int\nmkfifo1(')
            b=s.index('\n\n/*',a)
            create=s[a:b]
            create=replace_once(create,
                'mkfifo1(vfs_context_t ctx, user_addr_t upath, struct vnode_attr *vap, int fd)',
                'rd_create_special(vfs_context_t ctx, user_addr_t upath, struct vnode_attr *vap, int fd, enum vtype type)')
            create=replace_once(create,'OP_MKFIFO, LOCKPARENT', 'type == VFIFO ? OP_MKFIFO : OP_MKNOD, LOCKPARENT')
            create=replace_once(create,'VATTR_SET(vap, va_type, VFIFO);','VATTR_SET(vap, va_type, type);')
            s=(s[:a]+create+'\nstatic int\nmkfifo1(vfs_context_t ctx, user_addr_t path, struct vnode_attr *attr, int fd)\n'
               '{\n    return rd_create_special(ctx, path, attr, fd, VFIFO);\n}\n'+s[b:])
            s+='\n'+(HERE/'mounts/create.inc').read_text()
            s+='\n'+(HERE/'mounts/timestamps.inc').read_text()
            original = 'int\nchroot(proc_t p, struct chroot_args *uap, __unused int32_t *retval)'
            s = replace_once(s, original, """static int rd_chroot(proc_t, user_addr_t, vnode_t);
uint64_t rd_linux_mount_view_generation(proc_t);
int rd_linux_mount_view_issubdir(proc_t, vnode_t, vnode_t, vfs_context_t);
int
chroot(proc_t p, struct chroot_args *uap, __unused int32_t *retval)
{
    return rd_chroot(p, uap->path, NULLVP);
}

static int
rd_chroot(proc_t p, user_addr_t path, vnode_t boundary)""")
            a = s.index('static int\nrd_chroot(proc_t p, user_addr_t path, vnode_t boundary)')
            b = s.index('\n#define PATHSTATICBUFLEN', a)
            body = replace_once(s[a:b], 'UIO_USERSPACE, uap->path, ctx);',
                                'UIO_USERSPACE, path, ctx);')
            body = replace_once(body, '#if CONFIG_MACF\n\terror = mac_vnode_check_chroot',
                """    if (boundary) {
        int inside = 0;
        if (rd_linux_mount_view_generation(p)) {
            error = rd_linux_mount_view_issubdir(p, nd.ni_vp, boundary, ctx);
            inside = error == 0;
            if (error == ENOENT)
                error = EPERM;
        } else {
            error = vnode_issubdir(nd.ni_vp, boundary, &inside, ctx);
        }
        if (error || !inside) {
            vnode_put(nd.ni_vp);
            return error ? error : EPERM;
        }
    }
#if CONFIG_MACF
\terror = mac_vnode_check_chroot""")
            body = replace_once(body, '\tproc_fdlock(p);\n\ttvp = fdp->fd_rdir;',
                """\tproc_fdlock(p);
    if (boundary && fdp->fd_rdir != boundary) {
        proc_fdunlock(p);
        proc_dirs_unlock_exclusive(p);
        vnode_rele(nd.ni_vp);
        return EAGAIN;
    }
\ttvp = fdp->fd_rdir;""")
            s = s[:a] + body + s[b:]
            s=replace_once(s,'#include <sys/mount_internal.h>','#include <sys/mount_internal.h>\n#include "rdxnu_linux_statfs.h"')
            s=replace_once(s,'error = copyout(sfsp, uap->buf, sizeof(*sfsp));',
                'error = (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)?rd_linux_statfs_copyout(sfsp,uap->buf):copyout(sfsp,uap->buf,sizeof(*sfsp));')
            s=replace_once(s,'error = copyout(&sfs, uap->buf, sizeof(sfs));',
                'error = (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)?rd_linux_statfs_copyout(&sfs,uap->buf):copyout(&sfs,uap->buf,sizeof(sfs));')
            s=replace_once(s,'if(isstat64==2)rd_linux_mount_id=vfs_mount_id(vnode_mount(ndp->ni_vp))+1;',
                'if(isstat64==2){rd_linux_mount_id=vfs_mount_id(vnode_mount(ndp->ni_vp))+1;rd_linux_mount_root=vnode_isvroot(ndp->ni_vp);}')
            # A private optional argument only within this translation unit;
            # existing native callers and binary driver ABI stay unchanged.
            s=replace_once(s,'static int mount_common(', 'static uint64_t rd_mount_trace;\nstatic void rd_mount_step(unsigned step,int error){os_atomic_store(&rd_mount_trace,((uint64_t)step<<32)|(unsigned)error,relaxed); }\nstruct vnode_attr;\nstatic int mount_common(')
            s=replace_once(s,'int flags, uint32_t internal_flags, char *labelstr, vfs_context_t ctx);',
                'int flags, uint32_t internal_flags, char *labelstr, vfs_context_t ctx,struct vnode_attr *rd_root);')
            s=replace_once(s,'char *labelstr, vfs_context_t ctx)\n{\n#if !CONFIG_MACF',
                'char *labelstr, vfs_context_t ctx,struct vnode_attr *rd_root)\n{\n#if !CONFIG_MACF')
            for old,new in [
                ('syscall_flags, kern_flags, NULL, ctx);','syscall_flags, kern_flags, NULL, ctx,NULL);'),
                ('flags, KERNEL_MOUNT_FMOUNT, labelstr, ctx);','flags, KERNEL_MOUNT_FMOUNT, labelstr, ctx,NULL);'),
                ('    labelstr, ctx);','    labelstr, ctx,NULL);'),
                ('KERNEL_MOUNT_SNAPSHOT, NULL, ctx);','KERNEL_MOUNT_SNAPSHOT, NULL, ctx,NULL);')]:s=replace_once(s,old,new)
            s=replace_once(s,'error = VFS_MOUNT(mp, device_vnode, fsmountargs, ctx);','''/* Apple tmpfs rejects an initially read-only mount. Initialize the
         * unpublished filesystem writable, then use its native update path
         * to enable read-only enforcement before publishing any vnode. */
        uint32_t rd_ro=rd_root?(mp->mnt_flag&MNT_RDONLY):0;
        if(rd_ro)mp->mnt_flag&=~MNT_RDONLY;
        if(rd_root)rd_mount_step(9,0);
        error = VFS_MOUNT(mp, device_vnode, fsmountargs, ctx);
        mp->mnt_flag|=rd_ro;
        if(rd_root)rd_mount_step(10,error);''')
            anchor='\t\tvnode_lock_spin(vp);\n\t\tCLR(vp->v_flag, VMOUNT);\n\t\tvp->v_mountedhere = mp;'
            s=replace_once(s,anchor,'''        /* Apply Linux root inode options before publishing the new mount.
         * No guest can observe a default-mode/default-owner intermediate root. */
        if(rd_root){
            vnode_t rd_vp=NULLVP;rd_mount_step(11,0);error=VFS_ROOT(mp,&rd_vp,ctx);rd_mount_step(12,error);
            if(!error){
                uint32_t ro=mp->mnt_flag&MNT_RDONLY;mp->mnt_flag&=~MNT_RDONLY;
                /* The mount is not published yet. High-level vnode_setattr
                 * emits path-based FSEvents, which may wait for this mount to
                 * finish. Initialize the inode directly, then publish normally. */
                rd_mount_step(13,0);error=VNOP_SETATTR(rd_vp,rd_root,ctx);rd_mount_step(14,error);
                if(!error&&!VATTR_ALL_SUPPORTED(rd_root))error=ENOTSUP;
                mp->mnt_flag|=ro;vnode_put(rd_vp);
            }
            if(!error&&(flags&MNT_RDONLY)){
                mp->mnt_flag|=MNT_UPDATE;
                rd_mount_step(16,0);error=VFS_MOUNT(mp,device_vnode,fsmountargs,ctx);rd_mount_step(17,error);
                mp->mnt_flag&=~MNT_UPDATE;
            }
            if(error)goto out4;
        }
'''+anchor)
            s=replace_once(s,'static int mount_common(', 'static int rd_mount_track(mount_t,vfs_context_t);\nstatic void rd_mount_forget(mount_t);\nstatic int mount_common(')
            s=replace_once(s,'\t\tvnode_lock_spin(vp);\n\t\tCLR(vp->v_flag, VMOUNT);\n\t\tvp->v_mountedhere = mp;',
                '        error=rd_mount_track(mp,ctx);if(error)goto out4;\n\t\tvnode_lock_spin(vp);\n\t\tCLR(vp->v_flag, VMOUNT);\n\t\tvp->v_mountedhere = mp;')
            s=replace_once(s,'out4:\n\t(void)VFS_UNMOUNT(mp, MNT_FORCE, ctx);','out4:\n    rd_mount_forget(mp);\n\t(void)VFS_UNMOUNT(mp, MNT_FORCE, ctx);')
            s=replace_once(s,'\tlck_rw_done(&mp->mnt_rwlock);\n\tmount_list_remove(mp);','    rd_mount_forget(mp);\n\tlck_rw_done(&mp->mnt_rwlock);\n\tmount_list_remove(mp);')
            runtime=replace_once((HERE/'mounts/runtime.inc').read_text(),
                '/* RDXNU_NETWORK_SYSFS */',(HERE/'mounts/net_sysfs.inc').read_text())
            s+='\n#include <sys/mman.h>\n#include <kern/rdxnu_linux_state.h>\nuint64_t rd_linux_domain_id(struct proc *);\n'+(HERE/'mounts/topology.inc').read_text()+'\n'+(HERE/'mounts/native.inc').read_text()+'\n'+(HERE/'mounts/readdir.inc').read_text()+'\n'+(HERE/'mounts/diagnostic.inc').read_text()+'\n'+runtime+'\n'+(HERE/'mounts/devices.inc').read_text()+'\n'+(HERE/'mounts/pty.inc').read_text()+'\n'+(HERE/'cgroup/vfs.inc').read_text()+'\n'+(HERE/'cgroup/mount.inc').read_text()
            header=root/'bsd/vfs/rdxnu_linux_statfs.h'
            if header.exists():raise ValueError(f'refusing to replace {header}')
            edits[header]=(None,(HERE/'mounts/statfs.h').read_bytes())
        edits[path]=(before,s.encode())
        path=path.parent/'rdxnu_linux_statx.h';before,data=edits[path];s=data.decode()
        s=replace_once(s,'uint64_t mount_id)', 'uint64_t mount_id,bool mount_root)')
        s=replace_once(s,'    out.mask=0x7ff;', '    out.mask=0x7ff;out.attributes_mask=0x2000;if(mount_root)out.attributes=0x2000;')
        edits[path]=(before,s.encode())
    path=root/'bsd/kern/kern_time.c'
    before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
    s=data.decode()
    a=s.index('int\ngetitimer(struct proc *p,')
    b=s.index('\n/*',a)
    getter=s[a:b]
    start=getter.index('\tswitch (uap->which) {')
    end=getter.index('\n\n\tproc_spinunlock(p);',start)
    locked_read=getter[start:end].replace('switch (uap->which)', 'switch (which)')
    getter=getter[:start]+'\taitv = rd_itimer_read_locked(p, uap->which);'+getter[end:]
    common=('static struct itimerval\nrd_itimer_read_locked(struct proc *p, unsigned which)\n'
        '{\n    struct itimerval aitv = {};\n'+locked_read+'\n    return aitv;\n}\n\n')
    s=s[:a]+(HERE/'mounts/itimer.inc').read_text()+'\n'+common+getter+s[b:]
    a=s.index('int\nsetitimer(struct proc *p,')
    b=s.index('\n/*',a)
    setter=s[a:b]
    signature='setitimer(struct proc *p, struct setitimer_args *uap, int32_t *retval)'
    setter=replace_once(setter,'int\n'+signature,
        'static int\nrd_setitimer(struct proc *p, struct setitimer_args *uap, int32_t *retval, bool linux_timer)')
    setter=replace_once(setter,'\tstruct itimerval aitv;', '\tstruct itimerval aitv, previous = {};')
    setter=replace_once(setter,'\tif ((itvp = uap->itv)) {',
        '    itvp = uap->itv;\n    if (linux_timer) {\n'
        '        if (itvp && (error = rd_linux_itimer_copyin(itvp, &aitv))) return error;\n'
        '        if (!timerisset(&aitv.it_value)) timerclear(&aitv.it_interval);\n'
        '    } else if (itvp) {')
    setter=replace_once(setter,'\tif ((uap->itv = uap->oitv) &&', '\tif (!linux_timer && (uap->itv = uap->oitv) &&')
    setter=replace_once(setter,'\tif (itvp == 0) {', '\tif (!linux_timer && itvp == 0) {')
    if setter.count('\t\tproc_spinlock(p);')!=3:raise ValueError('native interval timer locking changed')
    setter=setter.replace('\t\tproc_spinlock(p);',
        '\t\tproc_spinlock(p);\n        if (linux_timer && uap->oitv) previous = rd_itimer_read_locked(p, uap->which);')
    setter=replace_once(setter,'\treturn 0;\n}',
        '    return linux_timer && uap->oitv ? rd_linux_itimer_copyout(&previous, uap->oitv) : 0;\n}')
    native_wrapper='\nint\n'+signature+'\n{\n    return rd_setitimer(p, uap, retval, false);\n}\n'
    s=s[:a]+setter+native_wrapper+s[b:]
    edits[path]=(before,s.encode())
    path=root/'bsd/kern/sys_generic.c';before,data=edits[path]
    data=replace_once(data.decode(),'"select", 0, selcontinue);',
        '"select", 0, (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)?NULL:selcontinue);').encode()
    edits[path]=(before,data+b'\n'+(HERE/'mounts/ioctl.inc').read_bytes())
    path=root/'bsd/vfs/vfs_lookup.c'
    before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
    text=data.decode()
    text=replace_once(text,'static int              lookup_handle_symlink(', 'int rd_linux_procfd_resolve(vnode_t,vnode_t *,vfs_context_t);\nstatic int              lookup_handle_symlink(')
    anchor='\t\tif ((error = lookup(ndp))) {\n\t\t\tgoto error_out;\n\t\t}\n'
    text=replace_once(text,anchor,anchor+"""
        /* Terminal Linux proc-fd magic links resolve to the descriptor's held
         * vnode. Keep NOFOLLOW, MAC and native open authorization authoritative. */
        if((cnp->cn_flags&ISSYMLINK)&&ndp->ni_pathlen==1&&
            (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)){
            vnode_t target=NULLVP;
            error=rd_linux_procfd_resolve(ndp->ni_vp,&target,ctx);
            if(error==ENOTSUP)error=0;
            else if(error)goto out_drop;
            else{
                if(ndp->ni_flag&(NAMEI_NOFOLLOW_ANY|NAMEI_RESOLVE_BENEATH))error=ENOTCAPABLE;
                else if(ndp->ni_loopcnt++>=MAXSYMLINKS)error=ELOOP;
#if CONFIG_MACF
                else error=mac_vnode_check_readlink(ctx,ndp->ni_vp);
#endif
                if(!error&&(cnp->cn_flags&(WANTPARENT|LOCKPARENT)))error=vnode_get(target);
                if(error){vnode_put(target);goto out_drop;}
                vnode_put(ndp->ni_vp);if(ndp->ni_dvp)vnode_put(ndp->ni_dvp);
                ndp->ni_vp=target;
                ndp->ni_dvp=(cnp->cn_flags&(WANTPARENT|LOCKPARENT))?target:NULLVP;
                /* Preserve the final component for native exec process naming.
                 * An empty name also matches the development panic-on-exit
                 * filter's empty default. No name-cache entry is published. */
                cnp->cn_flags&=~(ISSYMLINK|MAKEENTRY);
            }
        }
""")
    edits[path]=(before,text.encode())
    path=root/'osfmk/kern/processor.c'
    before,data=edits.get(path,(path.read_bytes(),path.read_bytes()))
    data+=b"\n#include <kern/misc_protos.h>\nint rd_linux_cpu_list(char *out,size_t capacity,bool online)\n{\n    size_t used=0;\n    for(processor_t cpu=processor_list;cpu;cpu=cpu->processor_list){\n        if(online&&os_atomic_load(&cpu->state,relaxed)<PROCESSOR_IDLE)continue;\n        int n=snprintf(out+used,capacity-used,\"%s%d\",used?\",\":\"\",cpu->cpu_id);\n        if(n<0||(size_t)n>=capacity-used)return -1;used+=n;\n    }\n    if(used+1>=capacity)return -1;out[used++]=\"\\n\"[0];out[used]=0;return (int)used;\n}\n"
    edits[path]=(before,data)
    path=root/'bsd/kern/kern_sig.c';before,data=edits[path]
    edits[path]=(before,data+b'\n'+(HERE/'mounts/sysinfo.inc').read_bytes())
    import inotify_prepare
    import memfd_prepare
    import lifecycle_prepare
    import sockets_prepare
    import ambient_prepare
    import selfsignal_prepare
    import vfork_prepare
    import pidfd_prepare
    import fdcleanup_prepare
    import service_setup_prepare
    import service_events_prepare
    import vfswatch_prepare
    import mountmonitor_prepare
    import mountnotify_prepare
    import mountapi_prepare
    import oom_policy_prepare
    edits = vfswatch_prepare.overlay(root,mountmonitor_prepare.overlay(root,mountnotify_prepare.overlay(root,service_events_prepare.overlay(root,mountapi_prepare.overlay(root,service_setup_prepare.overlay(root,fdcleanup_prepare.overlay(root,pidfd_prepare.overlay(root,vfork_prepare.overlay(root,selfsignal_prepare.overlay(root,ambient_prepare.overlay(root,sockets_prepare.overlay(root,lifecycle_prepare.overlay(root,memfd_prepare.overlay(root,inotify_prepare.overlay(root,edits)))))))))))))))
    import exec_policy_prepare
    import mdwe_prepare
    import threads_prepare
    import seccomp_prepare
    import landlock_prepare
    edits = oom_policy_prepare.overlay(root, edits)
    edits = exec_policy_prepare.overlay(root, edits)
    edits = mdwe_prepare.overlay(root, edits)
    edits = threads_prepare.overlay(root, edits)
    return landlock_prepare.overlay(root, seccomp_prepare.overlay(root, edits))
