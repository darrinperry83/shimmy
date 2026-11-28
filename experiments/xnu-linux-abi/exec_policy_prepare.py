"""Preserve native credential checks and VFS atime policy during service launch."""
from pathlib import Path
from elf_prepare import replace_once

HERE = Path(__file__).resolve().parent


def overlay(root, edits):
    def get(relative):
        path = root / relative
        before, data = edits[path]
        return path, before, data.decode()

    path, before, text = get('bsd/kern/kern_credential.c')
    anchor = 'macextensions, disjoint, update_return);\n\t\treturn true;'
    text = replace_once(text, anchor,
        '''macextensions, disjoint, update_return);
        /* MAC's check hook predicts a label update, not a privilege gain.
         * Evaluate its real result on the unpublished model. Preserve a
         * policy rejection and refuse transitions marked disjoint. */
        if ((os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_NO_NEW_PRIVS) &&
            (*disjoint || *update_return)) {
            if (!*update_return) *update_return = EPERM;
            mac_cred_label_destroy(model);
            return false;
        }
        return true;''')
    edits[path] = before, text.encode()

    path, before, text = get('bsd/sys/file_internal.h')
    anchor = '#define FG_HAS_OFDLOCK  0x400   /* Has or has had an OFD lock */'
    text = replace_once(text, anchor, anchor + '\n#define FG_RDXNU_NOATIME 0x800 /* Linux open description suppresses atime */')
    edits[path] = before, text.encode()

    path, before, text = get('bsd/kern/rdxnu_linux_exec.h')
    anchor = '    if (nr==167 && a0==36) {'
    text = replace_once(text, anchor, """    if (nr == 167 && a0 == 38) { /* PR_SET_NO_NEW_PRIVS */
        if (a1 != 1 || (a2 | a3 | get_saved_state_reg(state, 4))) return -22;
        os_atomic_or(&p->p_ladvflag, P_RDXNU_NO_NEW_PRIVS, release);
        return 0;
    }
    if (nr == 167 && a0 == 39) { /* PR_GET_NO_NEW_PRIVS */
        if (a1 | a2 | a3 | get_saved_state_reg(state, 4)) return -22;
        return (os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_NO_NEW_PRIVS) != 0;
    }
""" + anchor)
    anchor = 'static int64_t rd_linux_files(struct proc *p, arm_saved_state_t *state, uint64_t nr)'
    text = replace_once(text, anchor,
        'int rd_linux_open_noatime(int,user_addr_t,int,int32_t *);\n'
        'bool rd_linux_noatime_fd(proc_t,int);\n' + anchor)
    text = replace_once(text, '/* O_PATH, O_DIRECT, O_NOATIME, O_TMPFILE and unknown bits are deferred.',
                        '/* O_PATH is handled separately. O_DIRECT and O_TMPFILE remain deferred.')
    text = replace_once(text, '0x20000 | 0x80000 | 0x100000;',
                        '0x20000 | 0x40000 | 0x80000 | 0x100000;')
    text = replace_once(text, '        error = openat(p,&args,&result);',
                        '        if (a2 & 0x40000) error = rd_linux_open_noatime(args.fd,a1,flags,&result);\n'
                        '        else error = openat(p,&args,&result);')
    text = replace_once(text, '            if(native&O_SYNC)result|=0x101000;',
                        '            if(native&O_SYNC)result|=0x101000;\n'
                        '            if(rd_linux_noatime_fd(p,(int)a0))result|=0x40000;')
    edits[path] = before, text.encode()

    path, before, text = get('bsd/vfs/vfs_syscalls.c')
    anchor = 'int\nopen1(vfs_context_t ctx, struct nameidata *ndp, int uflags,'
    text = replace_once(text, anchor,
        '/* This private callback identifies a Linux O_NOATIME open inside open1.\n'
        ' * It runs before the native allocator has attached the fileglob. */\n'
        'static void rd_noatime_open_marker(struct fileproc *fp, void *arg)\n'
        '{ (void)fp; (void)arg; }\n\n' + anchor)
    anchor = 'if ((error = dupfdopen(p, indx, uu->uu_dupfd, flags, error)) == 0) {'
    text = replace_once(text, anchor,
        'if (fp_init != rd_noatime_open_marker &&\n'
        '\t\t\t    (error = dupfdopen(p, indx, uu->uu_dupfd, flags, error)) == 0) {')
    anchor = '\tfp_set_data(fp, vp);\n\n#if CONFIG_FILE_LEASES'
    text = replace_once(text, anchor,
        '''\tfp_set_data(fp, vp);
        if (fp_init == rd_noatime_open_marker) {
            struct vnode_attr owner;
            VATTR_INIT(&owner);
            VATTR_WANTED(&owner, va_uid);
            error = vnode_getattr(vp, &owner, ctx);
            if (error) goto bad;
            uid_t uid = kauth_cred_getuid(vfs_context_ucred(ctx));
            if (!kauth_cred_issuser(vfs_context_ucred(ctx)) &&
                (!VATTR_IS_SUPPORTED(&owner, va_uid) || uid != owner.va_uid)) {
                error = EPERM;
                goto bad;
            }
            fp->fp_glob->fg_lflags |= FG_RDXNU_NOATIME;
        }

#if CONFIG_FILE_LEASES''')
    anchor = '#define OPEN_BY_ID_ENTITLEMENT'
    text = replace_once(text, anchor, (HERE / 'service_boot/noatime_open.inc').read_text() + '\n' + anchor)
    edits[path] = before, text.encode()

    path, before, text = get('bsd/vfs/vfs_vnops.c')
    anchor = '\terror = vn_read_common(vp, uio, fp->fp_glob->fg_flag, ctx);'
    text = replace_once(text, anchor,
        '\tstruct uthread *rd_atime_thread = NULL;\n'
        '\tif (fp->fp_glob->fg_lflags & FG_RDXNU_NOATIME) {\n'
        '\t\tstruct uthread *ut = current_uthread();\n'
        '\t\tif (!(ut->uu_flag & UT_ATIME_UPDATE)) {\n'
        '\t\t\tut->uu_flag |= UT_ATIME_UPDATE;\n'
        '\t\t\trd_atime_thread = ut;\n'
        '\t\t}\n'
        '\t}\n' + anchor +
        '\n\tif (rd_atime_thread) rd_atime_thread->uu_flag &= ~UT_ATIME_UPDATE;')
    edits[path] = before, text.encode()
    return edits
