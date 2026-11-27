"""Owned cgroup.events inotify notifications, layered on native mount support."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
    root=Path(root)
    path=root/'bsd/kern/rdxnu_linux_state.h';before,data=edits[path]
    edits[path]=(before,data+b'\n'+(HERE/'inotify/state.h').read_bytes())
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
    s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'inotify/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
    s=replace_once(s,'    else if(nr==29){', '    else if(nr==26||nr==27||nr==28)value=rd_linux_inotify_dispatch(p,state,nr);\n    else if(nr==25&&get_saved_state_reg(state,1)==3&&rd_linux_inotify_getfl(p,(int)get_saved_state_reg(state,0),&value)){}\n    else if(nr==29){')
    edits[path]=(before,s.encode())
    path=root/'bsd/kern/kern_sig.c';before,data=edits[path]
    edits[path]=(before,data+b'\n'+(HERE/'inotify/native.inc').read_bytes())
    path=root/'bsd/sys/file_internal.h';before,data=edits[path]
    s=replace_once(data.decode(),'DTYPE_RDXNU_SIGNALFD = 15','DTYPE_RDXNU_SIGNALFD = 15,\n\tDTYPE_RDXNU_INOTIFY = 16');edits[path]=(before,s.encode())
    path=root/'bsd/sys/event_private.h';before,data=edits[path]
    s=replace_once(data.decode(),'#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 24)', '#define EVFILTID_RDXNU_INOTIFY     (EVFILT_SYSCOUNT + 24)\n#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 25)');edits[path]=(before,s.encode())
    path=root/'bsd/kern/kern_event.c';before,data=edits[path];s=data.decode()
    s=replace_once(s,'extern const struct filterops rd_sigfd_filtops;', 'extern const struct filterops rd_sigfd_filtops;\nextern const struct filterops rd_inotify_filtops;')
    s=replace_once(s,'\t[EVFILTID_RDXNU_SIGNALFD]', '\t[EVFILTID_RDXNU_INOTIFY]        = &rd_inotify_filtops,\n\t[EVFILTID_RDXNU_SIGNALFD]')
    s=replace_once(s,'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_SIGNALFD)error=ENOTSUP;', 'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_SIGNALFD&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY)error=ENOTSUP;')
    edits[path]=(before,s.encode())
    path=root/'bsd/kern/kern_descrip.c';before,data=edits[path]
    s=replace_once(data.decode(),'\tcase DTYPE_RDXNU_SIGNALFD:', '\tcase DTYPE_RDXNU_INOTIFY:\n\tcase DTYPE_RDXNU_SIGNALFD:');edits[path]=(before,s.encode())
    path=root/'bsd/vfs/vfs_vnops.c';before,data=edits[path]
    s=replace_once(data.decode(),'\terror = VNOP_CLOSE(vp, flags, ctx);',
        '\terror = VNOP_CLOSE(vp, flags, ctx);\n\textern void rd_linux_inotify_vnode_close(vnode_t,int);\n\trd_linux_inotify_vnode_close(vp,flags);')
    edits[path]=(before,s.encode())
    path=root/'bsd/vfs/vfs_subr.c'
    before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes())
    s=replace_once(data.decode(),'\tOSAddAtomicLong(1, &num_recycledvnodes);',
        '\textern void rd_linux_inotify_vnode_reclaim(vnode_t);\n\trd_linux_inotify_vnode_reclaim(vp);\n\tOSAddAtomicLong(1, &num_recycledvnodes);')
    edits[path]=(before,s.encode())
    return edits
