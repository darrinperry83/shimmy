"""Attach the Landlock ruleset backend to XNU's vnode operations."""
from pathlib import Path

from elf_prepare import replace_once

HERE = Path(__file__).resolve().parent / "landlock"
HEADER = '#include <sys/rdxnu_landlock_policy.h>\n'


def overlay(root, edits):
    root = Path(root)

    def read(relative):
        path = root / relative
        before, data = edits[path] if path in edits else (path.read_bytes(), path.read_bytes())
        return path, before, data.decode()

    def edit(relative, anchor, replacement):
        path, before, text = read(relative)
        edits[path] = before, replace_once(text, anchor, replacement).encode()

    edits[root / "bsd/sys/rdxnu_landlock_policy.h"] = None, (HERE / "policy.h").read_bytes()
    edit("bsd/sys/user.h", "\tstruct rd_seccomp_filter *rd_linux_seccomp;",
         "\tstruct rd_seccomp_filter *rd_linux_seccomp;\n"
         "\tstruct rd_landlock_layer *rd_linux_landlock;")
    edit("bsd/sys/file_internal.h", "DTYPE_RDXNU_FSOPEN = 18",
         "DTYPE_RDXNU_FSOPEN = 18,\n\tDTYPE_RDXNU_LANDLOCK = 19")

    for relative, anchor in [
        ("bsd/vfs/vfs_subr.c", "static int\nvn_create_reg("),
        ("bsd/vfs/vfs_vnops.c", "int\nvn_open_auth("),
        ("bsd/vfs/kpi_vfs.c", "int\nvnode_compound_open_available("),
        ("bsd/vfs/vfs_syscalls.c", "int\nopen1("),
        ("bsd/kern/kern_fork.c", "void\nuthread_destroy("),
        ("bsd/kern/kern_exec.c", '#include "rdxnu_linux_exec.h"'),
    ]:
        edit(relative, anchor, HEADER + anchor)

    path, before, text = read("bsd/vfs/vfs_syscalls.c")
    edits[path] = before, (text + "\n" + (HERE / "native.inc").read_text()).encode()
    edit("bsd/kern/kern_fork.c", "\trd_seccomp_cleanup(uth);",
         "\trd_seccomp_cleanup(uth);\n\trd_landlock_cleanup(uth);")
    edit("bsd/kern/rdxnu_linux_state.h", "void rd_seccomp_cleanup(struct uthread *);",
         "void rd_seccomp_cleanup(struct uthread *);\n"
         "void rd_landlock_inherit(struct uthread *, struct uthread *);")

    path, before, text = read("bsd/kern/rdxnu_linux_exec.h")
    for source, target in (
        ("current_uthread()", "get_bsdthread_info(thread)"),
        ("source", "target"),
        ("parent", "child"),
    ):
        text = replace_once(text, f"rd_seccomp_inherit({source}, {target});",
                            f"rd_seccomp_inherit({source}, {target});\n"
                            f"    rd_landlock_inherit({source}, {target});")
    text = replace_once(text, "if (current_uthread()->rd_linux_seccomp && (get_saved_state_esr(state) & 0xffff))",
                        "if ((current_uthread()->rd_linux_seccomp || rd_landlock_active()) &&\n"
                        "        (get_saved_state_esr(state) & 0xffff))")
    text = replace_once(text, "    else if (nr == 277) value = rd_seccomp_syscall(p, state);", """
    else if (nr >= 444 && nr <= 446) {
        int32_t result=0;
        int error=rd_landlock_call(p,(unsigned)nr,get_saved_state_reg(state,0),
            get_saved_state_reg(state,1),get_saved_state_reg(state,2),
            get_saved_state_reg(state,3),&result);
        if (error==ENOTTY) value=-77; /* EBADFD for an incompatible file description. */
        else if (error==ENOMSG) value=-42;
        else value=error?-rd_linux_errno(error):result;
    }
    else if (nr == 277) value = rd_seccomp_syscall(p, state);""")
    text = replace_once(text, "case 439: case 441: case 452:",
                        "case 439: case 441: case 444: case 445: case 446: case 452:")
    edits[path] = before, text.encode()

    edit("bsd/vfs/vfs_syscalls.c", "int rd_linux_mount_authorize(proc_t p)\n{",
         "int rd_linux_mount_authorize(proc_t p)\n{\n    if (rd_landlock_active()) return EPERM;")
    edit("bsd/kern/rdxnu_interp_image.h",
         "vnode_lookup(main->interpreter,0,&vp,imgp->ip_vfs_context)",
         "rd_landlock_lookup_exec(main->interpreter,&vp,imgp->ip_vfs_context)")
    edit("bsd/kern/kern_exec.c", '\tbool rd_linux = !memcmp(imgp->ip_vdata, "\\177ELF", 4);',
         '\tbool rd_linux = !memcmp(imgp->ip_vdata, "\\177ELF", 4);\n'
         '\tif (!rd_linux && rd_landlock_active()) return EACCES;')
    edit("bsd/kern/kern_exec.c", "again:\n\terror = namei(ndp);",
         """again:
    if (rd_landlock_active()) ndp->ni_cnd.cn_flags|=WANTPARENT;
\terror = namei(ndp);""")
    edit("bsd/kern/kern_exec.c", "\timgp->ip_vp = ndp->ni_vp;       /* if set, need to vnode_put() at some point */",
         """\timgp->ip_vp = ndp->ni_vp;       /* if set, need to vnode_put() at some point */
    if (rd_landlock_active()) {
        error=rd_landlock_check(ndp->ni_vp,ndp->ni_dvp,RD_LL_EXECUTE,imgp->ip_vfs_context);
        if (ndp->ni_dvp) {
            vnode_put(ndp->ni_dvp);
            ndp->ni_dvp=NULLVP;
        }
        if (error) goto bad_notrans;
    }""")

    edit("bsd/vfs/kpi_vfs.c", "\treturn (vp->v_mount->mnt_compound_ops & opid) != 0;",
         """    /* Landlock needs the resolved operands before a compound operation
     * can open, replace or remove a directory entry. */
    if (rd_landlock_active()) return 0;
\treturn (vp->v_mount->mnt_compound_ops & opid) != 0;""")

    path, before, text = read("bsd/vfs/vfs_vnops.c")
    anchor = "int\nvn_open_auth("
    text = replace_once(text, anchor, """static int
rd_ll_open(vnode_t vp, vnode_t dvp, int fmode, vfs_context_t ctx)
{
    uint32_t access=0;
    if (fmode&FREAD) access|=vp && vnode_isdir(vp)?RD_LL_READ_DIR:RD_LL_READ_FILE;
    if (fmode&FWRITE) access|=RD_LL_WRITE_FILE;
    if (fmode&FEXEC) access|=RD_LL_EXECUTE;
    return rd_landlock_check(vp,dvp,access,ctx);
}

""" + anchor)
    anchor = "\t\tbatched = vnode_compound_open_available(dvp);\n\n\t\t/* not found, create */"
    text = replace_once(text, anchor, """\t\tbatched = vnode_compound_open_available(dvp);
        error=rd_ll_open(vp,dvp,fmode,ctx);
        if (error) {
            vnode_put(dvp);
            ndp->ni_dvp=NULLVP;
            goto bad;
        }

\t\t/* not found, create */""")
    anchor = "\t\t\t/* Check for batched lookup-open */"
    text = replace_once(text, anchor, """            error=rd_ll_open(vp,dvp,fmode,ctx);
            if (error) break;

""" + anchor)
    edits[path] = before, text.encode()

    def inside(relative, start, end, anchor, replacement):
        path, before, text = read(relative)
        lo = text.index(start)
        hi = text.index(end, lo)
        section = replace_once(text[lo:hi], anchor, replacement)
        edits[path] = before, (text[:lo] + section + text[hi:]).encode()

    subr = "bsd/vfs/vfs_subr.c"
    inside(subr, "\nvn_create(vnode_t", "\nvnode_authorize_init(",
           "\n{", """\n{
    int landlock=rd_landlock_check(NULLVP,dvp,rd_landlock_create_right(vap->va_type),ctx);
    if (landlock) return landlock;""")
    inside(subr, "\nvn_authorize_unlink(", "\nvn_authorize_open_existing(",
           "\tint error = 0;", """\tint error=rd_landlock_check(NULLVP,dvp,rd_landlock_remove_right(vp->v_type),ctx);
    if (error) return error;""")
    inside(subr, "\nvn_authorize_rmdir(", "\nvnode_authorize(",
           "vfs_context_t ctx, void *reserved)\n{", """vfs_context_t ctx, void *reserved)
{
    int landlock=rd_landlock_check(NULLVP,dvp,RD_LL_REMOVE_DIR,ctx);
    if (landlock) return landlock;""")
    inside(subr, "\nvn_authorize_mkdir(", "\nvn_authorize_rmdir(", "\tint error;", """\tint error=rd_landlock_check(NULLVP,dvp,RD_LL_MAKE_DIR,ctx);
    if (error) return error;""")
    inside(subr, "\nvn_authorize_renamex_with_paths(", "\nvn_authorize_mkdir(",
           "\tbool swap = flags & VFS_RENAME_SWAP;",
           """\tbool swap = flags & VFS_RENAME_SWAP;
    if (rd_landlock_active()) {
        uint32_t from=rd_landlock_remove_right(fvp->v_type);
        uint32_t to=rd_landlock_create_right(fvp->v_type);
        if (tvp) to|=rd_landlock_remove_right(tvp->v_type);
        if (swap && tvp) from|=rd_landlock_create_right(tvp->v_type);
        if (fdvp!=tdvp) {
            error=rd_landlock_check(NULLVP,fdvp,from,ctx);
            if (!error) error=rd_landlock_check(NULLVP,tdvp,to,ctx);
            return error?error:EXDEV;
        }
        error=rd_landlock_check(NULLVP,fdvp,from|to,ctx);
        if (error) return error;
    }""")
    inside("bsd/vfs/vfs_syscalls.c", "\nsymlinkat_internal(", "\nsymlink(",
           "\t/* authorize */", """    error=rd_landlock_check(NULLVP,dvp,RD_LL_MAKE_SYM,ctx);
    if (error) goto skipit;
\t/* authorize */""")

    syscalls = "bsd/vfs/vfs_syscalls.c"
    link_start, link_end = "\nlinkat_internal(", "\nlink("
    inside(syscalls, link_start, link_end, "\tvnode_t vp, pvp, dvp, lvp;",
           "\tvnode_t vp, pvp, dvp, lvp;\n\tvnode_t source_parent=NULLVP;")
    inside(syscalls, link_start, link_end, "\tfollow = (flag & AT_SYMLINK_FOLLOW) ? FOLLOW : NOFOLLOW;",
           """\tfollow = (flag & AT_SYMLINK_FOLLOW) ? FOLLOW : NOFOLLOW;
    if (rd_landlock_active()) follow|=WANTPARENT;""")
    inside(syscalls, link_start, link_end, "\tvp = nd.ni_vp;\n\n\tnameidone(&nd);",
           """\tvp = nd.ni_vp;
    if (rd_landlock_active()) source_parent=nd.ni_dvp;

\tnameidone(&nd);""")
    inside(syscalls, link_start, link_end, "\tlvp = nd.ni_vp;\n",
           """\tlvp = nd.ni_vp;
    if (rd_landlock_active()) {
        error=rd_landlock_check(NULLVP,dvp,rd_landlock_create_right(vp->v_type),ctx);
        if (error) goto out2;
        if (source_parent!=dvp) {
            error=EXDEV;
            goto out2;
        }
    }
""")
    inside(syscalls, link_start, link_end, "\tvnode_put(vp);\n\n\tif (do_retry)",
           """\tvnode_put(vp);
    if (source_parent) {
        vnode_put(source_parent);
        source_parent=NULLVP;
    }

\tif (do_retry)""")

    return edits
