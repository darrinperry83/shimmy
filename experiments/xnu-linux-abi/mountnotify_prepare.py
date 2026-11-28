"""Native mount-report observers and priority poll/epoll delivery."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent


def overlay(root,edits):
    def read(relative):
        path=root/relative
        before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes())
        return path,before,data.decode()
    path,before,text=read('bsd/sys/event_private.h')
    text=replace_once(text,'#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 27)',
        '#define EVFILTID_RDXNU_MOUNTINFO   (EVFILT_SYSCOUNT + 27)\n#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 28)')
    edits[path]=(before,text.encode())
    path,before,text=read('bsd/vfs/vfs_syscalls.c')
    text=replace_once(text,'static int rd_mount_track(mount_t,vfs_context_t);',
        'static int rd_mountinfo_adopt(struct fileproc *,vfs_context_t);\nstatic void rd_mount_published(mount_t);\nstatic void rd_mount_hidden(mount_t);\nstatic int rd_mount_track(mount_t,vfs_context_t);')
    text=replace_once(text,'\t\tlck_rw_done(&mp->mnt_rwlock);\n\t\tis_rwlock_locked = FALSE;\n\n\t\t/* Check if this mounted file system supports EAs',
        '\t\tlck_rw_done(&mp->mnt_rwlock);\n\t\tis_rwlock_locked = FALSE;\n        rd_mount_published(mp);\n\n\t\t/* Check if this mounted file system supports EAs')
    text=replace_once(text,'\t\tif (!error) {\n\t\t\tenablequotas(mp, ctx);\n\t\t}',
        '\t\tif (!error) {\n\t\t\tenablequotas(mp, ctx);\n            rd_mount_published(mp);\n\t\t}')
    # Native unmount has completed every fallible step before forgetting.
    text=replace_once(text,'    rd_mount_forget(mp);\n\tlck_rw_done(&mp->mnt_rwlock);',
        '    rd_mount_hidden(mp);\n    rd_mount_forget(mp);\n\tlck_rw_done(&mp->mnt_rwlock);')
    text=replace_once(text,'else{rd_mount_set_unpublished(mp,false);fs->attached=true;',
        'else{rd_mount_set_unpublished(mp,false);rd_mount_published(mp);fs->attached=true;')
    # A lazy detach removes visibility without destroying the live filesystem.
    text=replace_once(text,'        mount_list_remove(mp);',
        '        mount_list_remove(mp);rd_mount_hidden(mp);')
    # Adopt only after all fallible native open work. Later publication cannot
    # take fp_free's no-fo_close error path with an installed sidecar.
    text=replace_once(text,'\tvnode_put(vp);\n\n\t/*\n\t * The first terminal open',
        '    error=rd_mountinfo_adopt(fp,ctx);if(error)goto bad;\n\tvnode_put(vp);\n\n\t/*\n\t * The first terminal open')
    text+='\n'+(HERE/'mountnotify/native.inc').read_text()
    edits[path]=(before,text.encode())
    path,before,text=read('bsd/kern/sys_generic.c')
    text=replace_once(text,'static int poll_callback(struct kevent_qos_s *, kevent_ctx_t);',
        'bool rd_linux_mountinfo_fd(proc_t,int);\nvoid rd_linux_mountinfo_ack(proc_t,int,uint64_t);\nstatic int poll_callback(struct kevent_qos_s *, kevent_ctx_t);')
    text=replace_once(text,'if(!(fds[i].events&RD_POLL_INTEREST)){',
        'bool mountinfo=rd_linux_mountinfo_fd(p,fds[i].fd);\n            if(!(fds[i].events&RD_POLL_INTEREST)||((fds[i].events&POLLPRI)&&!mountinfo)){')
    text=replace_once(text,'bool supported=fp->f_type==DTYPE_PIPE;',
        'bool supported=mountinfo||((fds[i].events&POLLPRI)?fp->f_type==DTYPE_SOCKET:fp->f_type==DTYPE_PIPE);')
    text=replace_once(text,'if((os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)&&!(events&RD_POLL_INTEREST)){',
        'if((os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)&&rd_linux_mountinfo_fd(p,fds[i].fd)){\n            kev.filter=EVFILT_READ;kev.fflags=0x40000000U|(uint16_t)events;\n            rc=kevent_register(kq,&kev,NULL);assert((rc&FILTER_REGISTER_WAIT)==0);\n        }else if((os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)&&!(events&RD_POLL_INTEREST)){')
    text=replace_once(text,'\tcase EVFILT_READ:\n\t\tif (fds->revents & POLLHUP)',
        '\tcase EVFILT_READ:\n        if(kevp->fflags&0x40000000U){\n            fds->revents|=(short)kevp->data&(fds->events|POLLERR);\n            rd_linux_mountinfo_ack(current_proc(),fds->fd,kevp->ext[0]);break;\n        }\n\t\tif (fds->revents & POLLHUP)')
    edits[path]=(before,text.encode())
    path,before,text=read('bsd/kern/kern_event.c')
    text=replace_once(text,'extern const struct filterops rd_sockstate_filtops;',
        'extern const struct filterops rd_sockstate_filtops;\nextern const struct filterops rd_mountinfo_filtops;\nbool rd_linux_mountinfo_fileglob(struct fileglob *);\nvoid rd_linux_mountinfo_ack(proc_t,int,uint64_t);')
    text=replace_once(text,'\t[EVFILTID_RDXNU_SOCKSTATE]',
        '\t[EVFILTID_RDXNU_MOUNTINFO]      = &rd_mountinfo_filtops,\n\t[EVFILTID_RDXNU_SOCKSTATE]')
    text=replace_once(text,'    uint32_t *ready;\n};','    uint32_t *ready;uint64_t *generations;\n};')
    text=replace_once(text,'uint32_t *ready=kalloc_type(uint32_t,capacity,Z_WAITOK|Z_ZERO);',
        'uint32_t *ready=kalloc_type(uint32_t,capacity,Z_WAITOK|Z_ZERO);\n    uint64_t *generations=kalloc_type(uint64_t,capacity,Z_WAITOK|Z_ZERO);')
    text=replace_once(text,'if(!slots||!snapshot||!ready){','if(!slots||!snapshot||!ready||!generations){\n        kfree_type(uint64_t,capacity,generations);')
    text=replace_once(text,'uint32_t *old_ready=e->ready;', 'uint32_t *old_ready=e->ready;uint64_t *old_generations=e->generations;')
    text=replace_once(text,'e->ready=ready;e->capacity=capacity;', 'e->ready=ready;e->generations=generations;e->capacity=capacity;')
    text=replace_once(text,'kfree_type(uint32_t,old_capacity,old_ready);','kfree_type(uint32_t,old_capacity,old_ready);kfree_type(uint64_t,old_capacity,old_generations);')
    text=replace_once(text,'kfree_type(uint32_t,e->capacity,e->ready);','kfree_type(uint32_t,e->capacity,e->ready);kfree_type(uint64_t,e->capacity,e->generations);')
    text=replace_once(text,'bool used,armed,socket;', 'bool used,armed,socket,mountinfo;')
    text=replace_once(text,'bool is_socket=FILEGLOB_DTYPE(target->fp_glob)==DTYPE_SOCKET;',
        'bool is_socket=FILEGLOB_DTYPE(target->fp_glob)==DTYPE_SOCKET;\n    bool is_mountinfo=rd_linux_mountinfo_fileglob(target->fp_glob);')
    text=replace_once(text,'else if(FILEGLOB_DTYPE(target->fp_glob)==DTYPE_VNODE)error=EPERM;',
        'else if(FILEGLOB_DTYPE(target->fp_glob)==DTYPE_VNODE&&!is_mountinfo)error=EPERM;')
    text=replace_once(text,'else if(FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_PIPE',
        'else if(!is_mountinfo&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_PIPE')
    text=replace_once(text,'(event.events&~0x4000201dU)||(!is_socket&&!(event.events&5))',
        '(event.events&~(is_mountinfo?0x4000000fU:0x4000201dU))||(!is_mountinfo&&!is_socket&&!(event.events&5))')
    text=replace_once(text,'if(wanted&1)error=rd_ep_change(e,fd,EVFILT_READ,EV_ADD|EV_ENABLE,token);',
        'if(is_mountinfo&&op!=2)error=rd_ep_change_flags(e,fd,EVFILT_READ,EV_ADD|EV_ENABLE,token,0x40000000U|wanted);\n    else if(wanted&1)error=rd_ep_change(e,fd,EVFILT_READ,EV_ADD|EV_ENABLE,token);')
    text=replace_once(text,'if(old.events&1)(void)rd_ep_change(e,fd,EVFILT_READ,',
        'if(old.mountinfo)(void)rd_ep_change_flags(e,fd,EVFILT_READ,EV_ADD|(old.armed?EV_ENABLE:EV_DISABLE),prior,0x40000000U|old.events);\n            else if(old.events&1)(void)rd_ep_change(e,fd,EVFILT_READ,')
    text=replace_once(text,'if(!(wanted&1)&&old.used&&(old.events&1))',
        'if(old.used&&((old.mountinfo&&op==2)||(!old.mountinfo&&!(wanted&1)&&(old.events&1))))')
    text=replace_once(text,'.socket=is_socket,.events=wanted', '.socket=is_socket,.mountinfo=is_mountinfo,.events=wanted')
    text=replace_once(text,'unsigned capacity;};', 'unsigned capacity;uint64_t *generations;};')
    text=replace_once(text,'if(kev->filter==EVFILT_SOCK){',
        'if(s->mountinfo){bits|=(uint32_t)kev->data;scan->generations[index]=kev->ext[0];}\n    else if(kev->filter==EVFILT_SOCK){')
    text=replace_once(text,'.capacity=e->capacity};', '.capacity=e->capacity,.generations=e->generations};')
    text=replace_once(text,'memset(scan.ready,0,scan.capacity*sizeof(*scan.ready));',
        'memset(scan.ready,0,scan.capacity*sizeof(*scan.ready));\n        memset(scan.generations,0,scan.capacity*sizeof(*scan.generations));')
    text=replace_once(text,'if(s->events&0x40000000U){',
        'if(s->mountinfo)rd_linux_mountinfo_ack(p,s->fd,scan.generations[i]);\n                if(s->events&0x40000000U){')
    text=replace_once(text,'if(s->events&1)(void)rd_ep_change(e,s->fd,EVFILT_READ,EV_DISABLE,0);',
        'if(s->mountinfo||(s->events&1))(void)rd_ep_change(e,s->fd,EVFILT_READ,EV_DISABLE,0);')
    edits[path]=(before,text.encode())
    return edits
