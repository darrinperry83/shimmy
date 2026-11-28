/* Fileglob sidecars for pollable proc nodes. Native vnode I/O, offsets and close retain
 * their ownership. Registry -> observer lock; neither callback acquires VFS
 * locks. Only delivery acknowledges generation, never speculative f_event. */
#include <sys/select.h>
#include <sys/eventvar.h>
#define RD_MOUNTINFO_EVENT 0x40000000U
static LCK_GRP_DECLARE(rd_mountinfo_group,"rd_linux_mountinfo");
static LCK_MTX_DECLARE(rd_mountinfo_registry_lock,&rd_mountinfo_group);
struct rd_mountinfo {
    struct fileops ops;struct rd_mountinfo *next;lck_mtx_t lock;
    struct selinfo select;struct rd_linux_domain *owner;
    uint64_t domain,generation,observed;
    bool hostname;
};
static struct rd_mountinfo *rd_mountinfo_observers;
static uint64_t rd_mountinfo_live;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_mountinfo_live,CTLFLAG_RD,&rd_mountinfo_live,"Live Linux mount-report descriptions");
static int rd_mountinfo_close(struct fileglob *,vfs_context_t);
bool rd_linux_mountinfo_fileglob(struct fileglob *fg)
{return fg->fg_ops->fo_close==rd_mountinfo_close;}
bool rd_linux_mountinfo_fd(proc_t p,int fd)
{
    struct fileproc *fp=NULL;if(fp_lookup(p,fd,&fp,0))return false;
    bool owned=rd_linux_mountinfo_fileglob(fp->fp_glob);
    if(owned){struct rd_mountinfo *h=__DECONST(struct rd_mountinfo *,fp->fp_glob->fg_ops);owned=h->domain==rd_linux_domain_id(p);}
    fp_drop(p,fd,fp,0);return owned;
}
static void rd_proc_notify_locked(uint64_t domain, bool hostname_changed)
{
    for(struct rd_mountinfo *h=rd_mountinfo_observers;h;h=h->next)
    if(h->domain==domain&&h->hostname==hostname_changed){
        lck_mtx_lock(&h->lock);h->generation++;selwakeup(&h->select);
        KNOTE(&h->select.si_note,1);lck_mtx_unlock(&h->lock);
    }
}
static void rd_mountinfo_notify(uint64_t domain)
{
    if(!domain)return;lck_mtx_lock(&rd_mountinfo_registry_lock);
    rd_proc_notify_locked(domain,false);
    lck_mtx_unlock(&rd_mountinfo_registry_lock);
}

int rd_linux_sethostname(proc_t p, user_addr_t address, int length)
{
    if (kauth_cred_getuid(kauth_cred_get()) != 0) return EPERM;
    if (length < 0 || length >= RD_LINUX_HOSTNAME_SIZE) return EINVAL;
    char name[RD_LINUX_HOSTNAME_SIZE] = {};
    int error = length ? copyin(address, name, (size_t)length) : 0;
    if (error) return error;

    struct rd_linux_domain *domain = rd_linux_domain_hold(p);
    if (!domain) return EPERM;
    lck_mtx_lock(&rd_mountinfo_registry_lock);
    rd_linux_domain_set_hostname(domain, name);
    rd_proc_notify_locked(domain->identity, true);
    lck_mtx_unlock(&rd_mountinfo_registry_lock);
    rd_linux_domain_release(domain);
    return 0;
}
void rd_linux_mountinfo_ack(proc_t p,int fd,uint64_t generation)
{
    struct fileproc *fp=NULL;if(fp_lookup(p,fd,&fp,0))return;
    if(rd_linux_mountinfo_fileglob(fp->fp_glob)){
        struct rd_mountinfo *h=__DECONST(struct rd_mountinfo *,fp->fp_glob->fg_ops);
        lck_mtx_lock(&h->lock);
        if(h->domain==rd_linux_domain_id(p)&&generation>h->observed&&generation<=h->generation)
            h->observed=generation;
        lck_mtx_unlock(&h->lock);
    }
    fp_drop(p,fd,fp,0);
}
static uint32_t rd_mountinfo_bits(struct rd_mountinfo *h,uint32_t interests)
{
    /* Linux mounts_poll is always readable. A changed generation reports ERR
     * even when PRI was not requested, and polling acknowledges the change. */
    if (h->generation != h->observed) return 8U | (interests & 3U);
    return interests & (h->hostname ? 5U : 1U);
}
static int rd_mountinfo_select(struct fileproc *fp,int which,void *wql,vfs_context_t ctx)
{
    struct rd_mountinfo *h=__DECONST(struct rd_mountinfo *,fp->fp_glob->fg_ops);
    lck_mtx_lock(&h->lock);
    int ready=which==FREAD||(h->hostname&&which==FWRITE&&h->generation==h->observed);
    if(which==0&&h->generation!=h->observed){ready=1;h->observed=h->generation;}
    if(!ready)selrecord(vfs_context_proc(ctx),&h->select,wql);
    lck_mtx_unlock(&h->lock);return ready;
}
static int rd_mountinfo_close(struct fileglob *fg,vfs_context_t ctx)
{
    struct rd_mountinfo *h=__DECONST(struct rd_mountinfo *,fg->fg_ops);
    lck_mtx_lock(&rd_mountinfo_registry_lock);
    struct rd_mountinfo **slot=&rd_mountinfo_observers;
    while(*slot&&*slot!=h)slot=&(*slot)->next;assert(*slot==h);*slot=h->next;
    lck_mtx_unlock(&rd_mountinfo_registry_lock);
    lck_mtx_lock(&h->lock);selthreadclear(&h->select);lck_mtx_unlock(&h->lock);
    fg->fg_ops=&vnops;int error=vnops.fo_close(fg,ctx);
    rd_linux_domain_release(h->owner);lck_mtx_destroy(&h->lock,&rd_mountinfo_group);
    kfree_type(struct rd_mountinfo,h);os_atomic_dec(&rd_mountinfo_live,relaxed);return error;
}
static int rd_mountinfo_ready(struct knote *kn,struct kevent_qos_s *kev)
{
    struct rd_mountinfo *h=knote_kn_hook_get_raw(kn);
    uint32_t bits=rd_mountinfo_bits(h,kn->kn_sfflags);
    if(bits&&kev){
        kn->kn_fflags=RD_MOUNTINFO_EVENT;
        knote_fill_kevent(kn,kev,bits);
        kev->ext[0]=h->generation;
    }
    return bits!=0;
}
static int rd_mountinfo_event(struct knote *kn,long hint)
{(void)hint;return rd_mountinfo_ready(kn,NULL);}
static void rd_mountinfo_detach(struct knote *kn)
{
    struct rd_mountinfo *h=knote_kn_hook_get_raw(kn);lck_mtx_lock(&h->lock);
    KNOTE_DETACH(&h->select.si_note,kn);lck_mtx_unlock(&h->lock);
}
static int rd_mountinfo_process(struct knote *kn,struct kevent_qos_s *kev)
{
    struct rd_mountinfo *h=knote_kn_hook_get_raw(kn);lck_mtx_lock(&h->lock);
    int ready=rd_mountinfo_ready(kn,kev);lck_mtx_unlock(&h->lock);return ready;
}
static int rd_mountinfo_touch(struct knote *kn,struct kevent_qos_s *kev)
{
    struct rd_mountinfo *h=knote_kn_hook_get_raw(kn);lck_mtx_lock(&h->lock);
    kn->kn_sfflags=kev->fflags;int ready=rd_mountinfo_ready(kn,NULL);
    lck_mtx_unlock(&h->lock);return ready;
}
SECURITY_READ_ONLY_EARLY(struct filterops) rd_mountinfo_filtops={.f_isfd=1,
    .f_detach=rd_mountinfo_detach,.f_event=rd_mountinfo_event,
    .f_touch=rd_mountinfo_touch,.f_process=rd_mountinfo_process};
static int rd_mountinfo_kqfilter(struct fileproc *fp,struct knote *kn,struct kevent_qos_s *kev)
{
    if(kn->kn_filter!=EVFILT_READ||!(kev->fflags&RD_MOUNTINFO_EVENT)){
        knote_set_error(kn,ENOTSUP);return 0;
    }
    struct rd_mountinfo *h=__DECONST(struct rd_mountinfo *,fp->fp_glob->fg_ops);
    if(h->domain!=rd_linux_domain_id(current_proc())){knote_set_error(kn,EACCES);return 0;}
    lck_mtx_lock(&h->lock);kn->kn_filtid=EVFILTID_RDXNU_MOUNTINFO;
    kn->kn_sfflags=kev->fflags;knote_kn_hook_set_raw(kn,h);
    KNOTE_ATTACH(&h->select.si_note,kn);int ready=rd_mountinfo_ready(kn,NULL);
    lck_mtx_unlock(&h->lock);return ready;
}
/* Called with the open vnode iocount before fd publication, after the other
 * fallible open steps. No filesystem-node pointer survives this call. */
static int rd_mountinfo_adopt(struct fileproc *fp,vfs_context_t ctx)
{
    proc_t p=vfs_context_proc(ctx);
    if(!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return 0;
    vnode_t vp=fp_get_data(fp);if(vp->v_op!=rd_rt_vnode_ops)return 0;
    struct rd_rt_node *node=vnode_fsnode(vp);
    if(!node||(node->key!=RD_RT_MOUNTINFO&&node->key!=RD_RT_MOUNTS&&node->key!=RD_RT_HOSTNAME))return 0;
    if(node->fs->domain!=rd_linux_domain_id(p))return EACCES;
    struct rd_mountinfo *h=kalloc_type(struct rd_mountinfo,Z_WAITOK|Z_ZERO);
    if(!h)return ENOMEM;h->owner=rd_linux_domain_hold(p);
    if(!h->owner){kfree_type(struct rd_mountinfo,h);return EPERM;}
    h->domain=node->fs->domain;h->hostname=node->key==RD_RT_HOSTNAME;
    lck_mtx_init(&h->lock,&rd_mountinfo_group,LCK_ATTR_NULL);
    h->ops=vnops;h->ops.fo_close=rd_mountinfo_close;h->ops.fo_select=rd_mountinfo_select;
    h->ops.fo_kqfilter=rd_mountinfo_kqfilter;fp->fp_glob->fg_ops=&h->ops;
    lck_mtx_lock(&rd_mountinfo_registry_lock);h->next=rd_mountinfo_observers;rd_mountinfo_observers=h;
    os_atomic_inc(&rd_mountinfo_live,relaxed);lck_mtx_unlock(&rd_mountinfo_registry_lock);return 0;
}
