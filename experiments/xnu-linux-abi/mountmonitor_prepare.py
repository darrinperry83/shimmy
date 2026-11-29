"""Native edge-triggered mount events and nested epoll over native kqueues."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
    path=root/'bsd/kern/kern_event.c';before,data=edits[path];s=data.decode()
    s=replace_once(s,'#pragma mark kqread_filtops','#pragma mark kqread_filtops\nstatic struct kqueue *rd_kqueue_from_fp(struct fileproc *);\nstatic unsigned rd_kqueue_count(struct fileproc *);\nstatic unsigned rd_ep_refresh(struct fileproc *);')
    for first,last in [('static void\nfilt_kqdetach(', '#pragma mark proc_filtops'),('static int\nkqueue_select(', '__attribute__((noinline))\nstatic void\nkqfile_wakeup(')]:
        a=s.index(first);b=s.index(last,a);part=s[a:b].replace('fp_get_data(kn->kn_fp)','rd_kqueue_from_fp(kn->kn_fp)').replace('fp_get_data(fp)','rd_kqueue_from_fp(fp)');
        if first.startswith('static void'):part=part.replace('kq->kq_count','rd_kqueue_count(kn->kn_fp)')
        else:part=part.replace('int count = kq->kq_count;','int count = rd_kqueue_count(fp);')
        s=s[:a]+part+s[b:]
    s=replace_once(s,'static int\nfilt_kqprocess(struct knote *kn, struct kevent_qos_s *kev)\n{', 'static int\nfilt_kqprocess(struct knote *kn, struct kevent_qos_s *kev)\n{\n    if(FILEGLOB_DTYPE(kn->kn_fp->fp_glob)==DTYPE_RDXNU_EPOLL){unsigned ready=rd_ep_refresh(kn->kn_fp);if(ready)knote_fill_kevent(kn,kev,ready);return ready!=0;}')
    s=replace_once(s,'struct rd_ep_slot { int fd;', 'struct rd_epoll;\nstruct rd_ep_slot { struct rd_epoll *child;uint32_t pending;uint64_t pending_generation;int fd;')
    s=replace_once(s,'lck_mtx_t operation;unsigned cursor;uint32_t serial;', 'lck_mtx_t operation;unsigned cursor,walk_mark,walk_depth,pending_count;bool walk_active;uint32_t serial;')
    s=replace_once(s,'static struct rd_epoll *rd_ep_registry;', 'static struct rd_epoll *rd_ep_registry;\nstatic LCK_MTX_DECLARE(rd_ep_graph_lock,&rd_ep_group);\n'+(HERE/'reactor/nested.inc').read_text())
    s=replace_once(s,'{(void)fp;(void)which;(void)wql;(void)ctx;return 0;}', '{struct rd_epoll *e=fp_get_data(fp);if(e->owner!=current_proc()||!e->queue)return 0;unsigned observed=which==FREAD?rd_ep_refresh(fp):0;struct kqfile *q=(struct kqfile *)e->queue;kqlock(q);int ready=which==FREAD&&(observed||rd_kqueue_count(fp));if(!ready&&which==FREAD)selrecord(vfs_context_proc(ctx),&q->kqf_sel,wql);kqunlock(q);return ready;}')
    s=replace_once(s,'{(void)fp;(void)kev;knote_set_error(kn,ENOTSUP);return 0;}', '{struct rd_epoll *e=fp_get_data(fp);if(e->owner!=current_proc()||!e->queue){knote_set_error(kn,ENOTSUP);return 0;}return kqueue_kqfilter(fp,kn,kev);}')
    s=replace_once(s,'void rd_linux_epoll_owner_cleanup(struct proc *p)\n{','''void rd_linux_epoll_owner_cleanup(struct proc *p)
{
    /* Incoming watches must detach while every child queue still exists. */
    proc_fdlock(p);
    for(int fd=0;fd<p->p_fd.fd_knlistsize&&fd<p->p_fd.fd_nfiles;fd++){
        struct fileproc *fp=fp_get_noref_locked(p,fd);
        if(fp&&FILEGLOB_DTYPE(fp->fp_glob)==DTYPE_RDXNU_EPOLL){struct rd_epoll *e=fp_get_data(fp);if(e->owner==p)knote_fdclose(p,fd);}
    }
    proc_fdunlock(p);''')
    s=replace_once(s,'struct fileproc *fp;int error=fp_lookup(p,epfd,&fp,0);', 'struct fileproc *target=NULL,*fp;int error=fp_lookup(p,epfd,&fp,0);')
    s=replace_once(s,'struct rd_epoll *e=fp_get_data(fp);lck_mtx_lock(&e->operation);\n    if(e->owner!=p||!e->queue){error=ENOTSUP;goto out;}\n    struct fileproc *target;error=', 'struct rd_epoll *e=fp_get_data(fp);lck_mtx_lock(&rd_ep_graph_lock);lck_mtx_lock(&e->operation);\n    if(e->owner!=p||!e->queue){error=ENOTSUP;goto out;}\n    error=')
    s=replace_once(s,'bool is_mountinfo=rd_linux_mountinfo_fileglob(target->fp_glob);','bool is_mountinfo=rd_linux_mountinfo_fileglob(target->fp_glob);\n    bool is_fifo=FILEGLOB_DTYPE(target->fp_glob)==DTYPE_VNODE&&vnode_isfifo(fp_get_data(target));\n    struct rd_epoll *child=FILEGLOB_DTYPE(target->fp_glob)==DTYPE_RDXNU_EPOLL?fp_get_data(target):NULL;\n    if(child&&(child->owner!=p||!child->queue)){error=ENOTSUP;goto out;}')
    s=replace_once(s,'else if(FILEGLOB_DTYPE(target->fp_glob)==DTYPE_VNODE&&!is_mountinfo)error=EPERM;',
        'else if(FILEGLOB_DTYPE(target->fp_glob)==DTYPE_VNODE&&!is_mountinfo&&!is_fifo)error=EPERM;')
    s=replace_once(s,'else if(!is_mountinfo&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_PIPE',
        'else if(!child&&!is_mountinfo&&!is_fifo&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_PIPE')
    s=replace_once(s,'fp_drop(p,fd,target,0);if(error)goto out;', 'if(error)goto out;')
    s=replace_once(s,'is_mountinfo?0x4000000fU:0x4000201dU', 'is_mountinfo?0xc000000fU:0xc000201dU')
    # EV_CLEAR is copied at native attach time. For epoll MOD, update it
    # under the same kqueue/knote locks used to publish the new token.
    s=replace_once(s,'''int
kevent_register(struct kqueue *kq, struct kevent_qos_s *kev,
    struct knote **kn_out)
{''','''static int rd_kevent_register(struct kqueue *,struct kevent_qos_s *,
    struct knote **,bool);

int
kevent_register(struct kqueue *kq, struct kevent_qos_s *kev,
    struct knote **kn_out)
{
    return rd_kevent_register(kq,kev,kn_out,false);
}

static int
rd_kevent_register(struct kqueue *kq, struct kevent_qos_s *kev,
    struct knote **kn_out,bool update_edge)
{''')
    s=replace_once(s,'\t/* accept new kevent state */',
        '''    if(update_edge)kn->kn_flags=(kn->kn_flags&~EV_CLEAR)|(kev->flags&EV_CLEAR);
\t/* accept new kevent state */''')
    s=replace_once(s,'int rc=kevent_register(e->queue,&kev,NULL);',
        'int rc=rd_kevent_register(e->queue,&kev,NULL,(flags&EV_ADD)!=0);')
    s=replace_once(s,'uint32_t wanted=op==2?0:event.events;',
        '''uint32_t wanted=op==2?0:event.events;
    int add=EV_ADD|EV_ENABLE|((wanted&0x80000000U)?EV_CLEAR:0);''')
    for filter_name in ('EVFILT_READ','EVFILT_WRITE','EVFILT_SOCK'):
        s=s.replace(f'{filter_name},EV_ADD|EV_ENABLE,token',f'{filter_name},add,token')
    s=replace_once(s,'else{uint64_t prior=((uint64_t)old.generation<<32)|(unsigned)(slot+1);',
        '''else{uint64_t prior=((uint64_t)old.generation<<32)|(unsigned)(slot+1);
            int restore=EV_ADD|(old.armed?EV_ENABLE:EV_DISABLE)|((old.events&0x80000000U)?EV_CLEAR:0);''')
    s=s.replace('EV_ADD|(old.armed?EV_ENABLE:EV_DISABLE),prior','restore,prior')
    s=replace_once(s,'uint32_t generation=++e->serial;', 'if(child&&op!=2){error=rd_ep_validate_edge(e,child);if(error)goto out;}\n    uint32_t generation=++e->serial;')
    s=replace_once(s,'.mountinfo=is_mountinfo,.events=wanted', '.mountinfo=is_mountinfo,.child=child,.events=wanted')
    s=replace_once(s,'out:lck_mtx_unlock(&e->operation);fp_drop(p,epfd,fp,0);return error;', 'out:lck_mtx_unlock(&e->operation);lck_mtx_unlock(&rd_ep_graph_lock);if(target)fp_drop(p,fd,target,0);fp_drop(p,epfd,fp,0);return error;')
    s=replace_once(s,'struct rd_ep_event events[RD_EP_BATCH]={0};unsigned selected[RD_EP_BATCH]={0};', 'struct rd_ep_event events[RD_EP_BATCH]={0};unsigned selected[RD_EP_BATCH]={0};unsigned cached=0;')
    s=replace_once(s,'lck_spin_unlock(&rd_ep_registry_lock);\n    }\n    unsigned limit=', 'lck_spin_unlock(&rd_ep_registry_lock);\n        for(unsigned i=0;i<scan.capacity;i++)if(scan.slots[i].used&&scan.slots[i].armed&&scan.slots[i].pending){scan.ready[i]=scan.slots[i].pending;scan.generations[i]=scan.slots[i].pending_generation;cached++;}\n    }\n    unsigned limit=')
    s=replace_once(s,'.kec_process_flags=KEVENT_FLAG_POLL,.kec_poll_fds=(void *)&scan', '.kec_process_noutputs=cached,.kec_process_flags=KEVENT_FLAG_POLL,.kec_poll_fds=(void *)&scan')
    s=replace_once(s,'if(timeout==0)ctx->kec_process_flags|=KEVENT_FLAG_IMMEDIATE;', 'if(timeout==0||cached)ctx->kec_process_flags|=KEVENT_FLAG_IMMEDIATE;')
    s=replace_once(s,'if(error==ERESTART)error=EINTR;\n    if(!error){unsigned count=0,next=e->cursor;', '''if(error==ERESTART)error=EINTR;
    /* EV_CLEAR consumes a native delivery. Retain unselected ET edges and
     * copyout failures in the epoll object until userspace receives them. */
    lck_spin_lock(&rd_ep_registry_lock);
    for(unsigned i=0;i<scan.capacity;i++)if(scan.slots[i].used&&(scan.slots[i].events&0x80000000U)&&e->slots[i].used&&e->slots[i].generation==scan.slots[i].generation){e->slots[i].pending=scan.ready[i];e->slots[i].pending_generation=scan.generations[i];}
    lck_spin_unlock(&rd_ep_registry_lock);
    rd_ep_pending_publish(e);
    if(!error){unsigned count=0,next=e->cursor;''')
    s=replace_once(s,'if(s->mountinfo)rd_linux_mountinfo_ack(p,s->fd,scan.generations[i]);', 'if(s->mountinfo)rd_linux_mountinfo_ack(p,s->fd,scan.generations[i]);\n                lck_spin_lock(&rd_ep_registry_lock);if(e->slots[i].generation==s->generation)e->slots[i].pending=0;lck_spin_unlock(&rd_ep_registry_lock);')
    s=replace_once(s,'*result=(int32_t)count;e->cursor=next;', 'rd_ep_pending_publish(e);*result=(int32_t)count;e->cursor=next;')
    s=replace_once(s,'if(e->slots[i].used&&e->slots[i].fd==fd)e->slots[i].used=false;', 'if(e->slots[i].used&&e->slots[i].fd==fd){e->slots[i].used=false;e->slots[i].pending=0;unsigned ready=0;for(unsigned j=0;j<e->capacity;j++)if(e->slots[j].used&&e->slots[j].pending)ready++;os_atomic_store(&e->pending_count,ready,release);}')
    # pidfds become readable at exit and report HUP at reap. A subscription
    # with no EPOLLIN interest must not queue a permanent level event while
    # the process is a zombie.
    s=replace_once(s,'bool used,armed,socket,mountinfo;', 'bool used,armed,socket,mountinfo,pidfd;')
    s=replace_once(s,'    bool is_fifo=','    bool is_pidfd=FILEGLOB_DTYPE(target->fp_glob)==DTYPE_RDXNU_PIDFD;\n    bool is_fifo=')
    s=replace_once(s,'(!is_mountinfo&&!is_socket&&!(event.events&5))',
        '(!is_mountinfo&&!is_socket&&!is_pidfd&&!(event.events&5))')
    s=replace_once(s,'    else if(wanted&1)error=rd_ep_change(e,fd,EVFILT_READ,add,token);',
        '    else if(is_pidfd&&op!=2)error=rd_ep_change_flags(e,fd,EVFILT_READ,add,token,(wanted&1)?0:RD_PIDFD_REAP_ONLY);\n'
        '    else if(wanted&1)error=rd_ep_change(e,fd,EVFILT_READ,add,token);')
    s=replace_once(s,'            else if(old.events&1)(void)rd_ep_change(e,fd,EVFILT_READ,restore,prior);',
        '            else if(old.pidfd)(void)rd_ep_change_flags(e,fd,EVFILT_READ,restore,prior,(old.events&1)?0:RD_PIDFD_REAP_ONLY);\n'
        '            else if(old.events&1)(void)rd_ep_change(e,fd,EVFILT_READ,restore,prior);')
    s=replace_once(s,'if(old.used&&((old.mountinfo&&op==2)||(!old.mountinfo&&!(wanted&1)&&(old.events&1))))',
        'if(old.used&&(((old.mountinfo||old.pidfd)&&op==2)||(!old.mountinfo&&!old.pidfd&&!(wanted&1)&&(old.events&1))))')
    s=replace_once(s,'.mountinfo=is_mountinfo,.child=child,', '.mountinfo=is_mountinfo,.pidfd=is_pidfd,.child=child,')
    s=replace_once(s,'if(s->mountinfo||(s->events&1))', 'if(s->mountinfo||s->pidfd||(s->events&1))')
    s=replace_once(s,'int rd_linux_epoll_wait(struct proc *p,int fd,user_addr_t address,int maximum,int timeout,int32_t *result)',(HERE/'reactor/refresh.inc').read_text()+'\nint rd_linux_epoll_wait(struct proc *p,int fd,user_addr_t address,int maximum,int timeout,int32_t *result)')
    edits[path]=(before,s.encode())
    path=root/'bsd/vfs/vfs_syscalls.c';before,data=edits[path];s=data.decode()
    s=replace_once(s,'kn->kn_sfflags=kev->fflags;int ready=rd_mountinfo_ready(kn,NULL);', 'kn->kn_sfflags=kev->fflags;kn->kn_flags&=~EV_CLEAR;if(kev->fflags&0x80000000U)kn->kn_flags|=EV_CLEAR;int ready=rd_mountinfo_ready(kn,NULL);')
    s=replace_once(s,'kn->kn_sfflags=kev->fflags;knote_kn_hook_set_raw(kn,h);', 'kn->kn_sfflags=kev->fflags;if(kev->fflags&0x80000000U)kn->kn_flags|=EV_CLEAR;knote_kn_hook_set_raw(kn,h);')
    edits[path]=(before,s.encode())
    path=root/'bsd/kern/sys_generic.c';before,data=edits[path];s=data.decode()
    s=replace_once(s,'bool ep=type==DTYPE_RDXNU_EPOLL||((type==DTYPE_RDXNU_TIMERFD', 'bool ep=((type==DTYPE_RDXNU_TIMERFD')
    edits[path]=(before,s.encode())
    return edits
