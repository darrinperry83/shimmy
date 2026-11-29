/* Stable Linux process handles over native identities and exit/reap events.
 * Fileglobs own the handles; no proc reference survives a syscall or blocks exec.
 * Registry lock precedes object lock. Neither protects native proc lookup. */
#include <sys/select.h>
#include <sys/eventvar.h>
#include <sys/ioctl.h>
#include <sys/uio_internal.h>
static LCK_GRP_DECLARE(rd_pidfd_group,"rd_linux_pidfd");
static LCK_MTX_DECLARE(rd_pidfd_registry_lock,&rd_pidfd_group);
struct rd_pidfd {
    struct rd_pidfd *next;lck_mtx_t lock;struct selinfo select;
    pid_t pid;uint64_t unique,domain;bool exited,reaped;
};
static struct rd_pidfd *rd_pidfds;
static uint64_t rd_pidfd_live;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_pidfd_live,CTLFLAG_RD,&rd_pidfd_live,"Live Linux process handle descriptions");
static void rd_pidfd_wake(struct rd_pidfd *h)
{selwakeup(&h->select);KNOTE(&h->select.si_note,1);}
void rd_linux_pidfd_notify(proc_t p,long hint)
{
    if(!(hint&(NOTE_EXIT|NOTE_REAP))||proc_is_shadow(p)||!os_atomic_load(&rd_pidfd_live,relaxed))return;
    uint64_t unique=proc_uniqueid(p);lck_mtx_lock(&rd_pidfd_registry_lock);
    for(struct rd_pidfd *h=rd_pidfds;h;h=h->next)if(h->unique==unique){
        lck_mtx_lock(&h->lock);h->exited=true;if(hint&NOTE_REAP)h->reaped=true;
        rd_pidfd_wake(h);lck_mtx_unlock(&h->lock);
    }
    lck_mtx_unlock(&rd_pidfd_registry_lock);
}
static int rd_pidfd_bad_io(struct fileproc *fp,struct uio *uio,int flags,vfs_context_t ctx)
{(void)fp;(void)uio;(void)flags;(void)ctx;return EINVAL;}
static int rd_pidfd_ioctl(struct fileproc *fp,u_long cmd,caddr_t data,vfs_context_t ctx)
{(void)fp;(void)data;(void)ctx;return cmd==FIONBIO?0:ENOTTY;}
static int rd_pidfd_select(struct fileproc *fp,int which,void *wql,vfs_context_t ctx)
{
    struct rd_pidfd *h=fp_get_data(fp);lck_mtx_lock(&h->lock);
    int ready=which==FREAD&&h->exited;if(!ready)selrecord(vfs_context_proc(ctx),&h->select,wql);
    lck_mtx_unlock(&h->lock);return ready;
}
static int rd_pidfd_close(struct fileglob *fg,vfs_context_t ctx)
{
    (void)ctx;struct rd_pidfd *h=fg_get_data(fg);lck_mtx_lock(&rd_pidfd_registry_lock);
    struct rd_pidfd **link=&rd_pidfds;while(*link&&*link!=h)link=&(*link)->next;assert(*link==h);*link=h->next;
    lck_mtx_unlock(&rd_pidfd_registry_lock);lck_mtx_lock(&h->lock);selthreadclear(&h->select);lck_mtx_unlock(&h->lock);
    lck_mtx_destroy(&h->lock,&rd_pidfd_group);kfree_type(struct rd_pidfd,h);os_atomic_dec(&rd_pidfd_live,relaxed);return 0;
}
static int rd_pidfd_ready(struct knote *kn,struct kevent_qos_s *kev)
{
    struct rd_pidfd *h=knote_kn_hook_get_raw(kn);
    if(h->reaped)kn->kn_flags|=EV_EOF;
    bool ready=(kn->kn_sfflags&RD_PIDFD_REAP_ONLY)?h->reaped:h->exited;
    if(ready&&kev)knote_fill_kevent(kn,kev,1);return ready;
}
static int rd_pidfd_event(struct knote *kn,long hint){(void)hint;return rd_pidfd_ready(kn,NULL);}
static void rd_pidfd_detach(struct knote *kn)
{struct rd_pidfd *h=knote_kn_hook_get_raw(kn);lck_mtx_lock(&h->lock);KNOTE_DETACH(&h->select.si_note,kn);lck_mtx_unlock(&h->lock);}
static int rd_pidfd_process(struct knote *kn,struct kevent_qos_s *kev)
{struct rd_pidfd *h=knote_kn_hook_get_raw(kn);lck_mtx_lock(&h->lock);int ready=rd_pidfd_ready(kn,kev);lck_mtx_unlock(&h->lock);return ready;}
static int rd_pidfd_touch(struct knote *kn,struct kevent_qos_s *kev)
{
    struct rd_pidfd *h=knote_kn_hook_get_raw(kn);lck_mtx_lock(&h->lock);
    kn->kn_sfflags=kev->fflags;
    int ready=rd_pidfd_ready(kn,NULL);lck_mtx_unlock(&h->lock);return ready;
}
SECURITY_READ_ONLY_EARLY(struct filterops) rd_pidfd_filtops={.f_isfd=1,.f_detach=rd_pidfd_detach,
    .f_event=rd_pidfd_event,.f_touch=rd_pidfd_touch,.f_process=rd_pidfd_process};
static int rd_pidfd_kqfilter(struct fileproc *fp,struct knote *kn,struct kevent_qos_s *kev)
{
    if(kn->kn_filter!=EVFILT_READ){knote_set_error(kn,EINVAL);return 0;}
    struct rd_pidfd *h=fp_get_data(fp);lck_mtx_lock(&h->lock);
    kn->kn_sfflags=kev->fflags;
    kn->kn_filtid=EVFILTID_RDXNU_PIDFD;knote_kn_hook_set_raw(kn,h);KNOTE_ATTACH(&h->select.si_note,kn);
    int ready=rd_pidfd_ready(kn,NULL);lck_mtx_unlock(&h->lock);return ready;
}
static const struct fileops rd_pidfd_ops={.fo_type=DTYPE_RDXNU_PIDFD,.fo_read=rd_pidfd_bad_io,.fo_write=rd_pidfd_bad_io,
    .fo_ioctl=rd_pidfd_ioctl,.fo_select=rd_pidfd_select,.fo_close=rd_pidfd_close,.fo_kqfilter=rd_pidfd_kqfilter};
static proc_t rd_pidfd_find(proc_t observer,pid_t pid,bool *zombie)
{
    *zombie=false;proc_t p=proc_find(pid);
    if(!p){p=proc_find_zombref(pid);*zombie=p!=PROC_NULL;}
    if(p&&rd_linux_domain_id(observer)&&!rd_linux_pid_visible(observer,p)){
        if(*zombie)proc_drop_zombref(p);else proc_rele(p);return PROC_NULL;}
    return p;
}
int rd_linux_pidfd_open(proc_t p,pid_t visible,uint32_t flags,int32_t *result)
{
    if(visible<=0||(flags&~0x800U))return EINVAL;
    pid_t pid;int error=rd_linux_pid_selector(p,visible,&pid,false);if(error)return error;
    bool zombie=false;proc_t target=rd_pidfd_find(p,pid,&zombie);if(!target)return ESRCH;
    struct rd_pidfd *h=kalloc_type(struct rd_pidfd,Z_WAITOK|Z_ZERO);
    if(!h){if(zombie)proc_drop_zombref(target);else proc_rele(target);return ENOMEM;}
    h->pid=pid;h->unique=proc_uniqueid(target);h->domain=rd_linux_domain_id(target);
    lck_mtx_init(&h->lock,&rd_pidfd_group,LCK_ATTR_NULL);
    struct fileproc *fp;int fd;error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
    if(error){lck_mtx_destroy(&h->lock,&rd_pidfd_group);kfree_type(struct rd_pidfd,h);}
    else{
        fp->fp_glob->fg_flag=FREAD|FWRITE|((flags&0x800)?FNONBLOCK:0);fp->fp_flags|=FP_CLOEXEC;
        fp->fp_glob->fg_ops=&rd_pidfd_ops;fp_set_data(fp,h);
        /* A live proc ref prevents exit publication; a zombie ref prevents
         * reap. Publish the observer before releasing that short reference. */
        lck_mtx_lock(&rd_pidfd_registry_lock);h->exited=target->p_stat==SZOMB;h->next=rd_pidfds;rd_pidfds=h;os_atomic_inc(&rd_pidfd_live,relaxed);lck_mtx_unlock(&rd_pidfd_registry_lock);
        proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);*result=fd;
    }
    if(zombie)proc_drop_zombref(target);else proc_rele(target);return error;
}
static int rd_pidfd_get(proc_t p,int fd,struct fileproc **fp,struct rd_pidfd **h)
{
    int error=fp_lookup(p,fd,fp,0);if(error)return error;
    if((*fp)->fp_glob->fg_ops!=&rd_pidfd_ops){fp_drop(p,fd,*fp,0);return EBADF;}
    *h=fp_get_data(*fp);return 0;
}
int rd_linux_pidfd_fdinfo(proc_t p,int fd,char *out,size_t capacity)
{
    struct fileproc *fp;struct rd_pidfd *h;int error=rd_pidfd_get(p,fd,&fp,&h);if(error)return error;
    lck_mtx_lock(&h->lock);pid_t visible=h->reaped?-1:(h->domain==rd_linux_domain_id(p)?rd_linux_pid_public(p,h->pid):0);
    unsigned flags=2|((fp->fp_flags&FP_CLOEXEC)?0x80000:0)|((fp->fp_glob->fg_flag&FNONBLOCK)?0x800:0);
    int length=snprintf(out,capacity,"pos:\t0\nflags:\t0%o\nmnt_id:\t0\nino:\t%llu\nPid:\t%d\nNSpid:\t%d\n",flags,h->unique,visible,visible);
    lck_mtx_unlock(&h->lock);fp_drop(p,fd,fp,0);return length<0||(size_t)length>=capacity?ERANGE:0;
}
int rd_linux_pidfd_stat(struct fileglob *fg,struct stat64 *sb)
{
    struct rd_pidfd *h=fg_get_data(fg);bzero(sb,sizeof(*sb));sb->st_ino=h->unique;sb->st_mode=0600;sb->st_nlink=1;sb->st_blksize=PAGE_SIZE;return 0;
}
int rd_linux_pidfd_signal(proc_t p,int fd,unsigned signal,user_addr_t info,uint32_t flags)
{
    if(signal>64||flags)return EINVAL;if(info)return ENOTSUP;
    struct fileproc *fp;struct rd_pidfd *h;int error=rd_pidfd_get(p,fd,&fp,&h);if(error)return error;
    bool zombie=false;proc_t target=rd_pidfd_find(p,h->pid,&zombie);
    if(!target||proc_uniqueid(target)!=h->unique)error=ESRCH;
    else if(!rd_linux_pid_signal_supported(target,signal?rd_sig_native(signal):0))error=ENOTSUP;
    else if(signal&&!rd_sig_native(signal))error=rd_linux_queue_signal(p,target,signal);
    else if(!cansignal(p,kauth_cred_get(),target,signal?rd_sig_native(signal):0))error=EPERM;
    else if(signal&&!zombie)psignal(target,rd_sig_native(signal));
    if(target){if(zombie)proc_drop_zombref(target);else proc_rele(target);}
    fp_drop(p,fd,fp,0);return error;
}
int rd_linux_waitid_identity(proc_t,struct waitid_nocancel_args *,int32_t *,uint64_t);
int rd_linux_pidfd_wait(proc_t p,int fd,user_addr_t info,uint32_t options,user_addr_t usage)
{
    if((options&~0x100000fU)||!(options&0xe))return EINVAL;
    if((options&0xa)||usage)return ENOTSUP;
    struct fileproc *fp;struct rd_pidfd *h;int error=rd_pidfd_get(p,fd,&fp,&h);if(error)return error;
    bool nonblock=(fp->fp_glob->fg_flag&FNONBLOCK)!=0;
    if(rd_linux_domain_id(p)&&h->domain!=rd_linux_domain_id(p))error=ECHILD;
    else{
        struct waitid_nocancel_args args={.idtype=P_PID,.id=(id_t)h->pid,.infop=info,.options=WEXITED};int32_t result;
        if((options&1)||nonblock)args.options|=WNOHANG;if(options&0x1000000)args.options|=WNOWAIT;
        error=rd_linux_waitid_identity(p,&args,&result,h->unique);
        if(!error&&nonblock&&!(options&1)){int signo=0;error=copyin(info,&signo,sizeof(signo));if(!error&&!signo)error=EAGAIN;}
    }
    fp_drop(p,fd,fp,0);return error;
}

struct rd_pidfd_info {
    uint64_t mask, cgroupid;
    uint32_t pid, tgid, ppid, ruid, rgid, euid, egid, suid, sgid, fsuid, fsgid;
    int32_t exit_code;
    uint32_t coredump[4];
    uint64_t supported_mask;
};
_Static_assert(sizeof(struct rd_pidfd_info) == 88, "Linux pidfd_info layout");

pid_t rd_linux_pid_parent(proc_t);
int rd_linux_pidfd_info(proc_t, int, uint32_t, user_addr_t);
int
rd_linux_pidfd_info(proc_t p, int fd, uint32_t request, user_addr_t output)
{
    const uint64_t core = (1ULL << 0) | (1ULL << 1);
    const uint64_t report_supported = 1ULL << 5;
    size_t size = (request >> 16) & 0x3fffU;
    if (!output || size < 64) return EINVAL;

    struct fileproc *fp;
    int error = fp_lookup(p, fd, &fp, 0);
    if (error) return error;
    if (fp->fp_glob->fg_ops != &rd_pidfd_ops) {
        fp_drop(p, fd, fp, 0);
        return ENOTTY;
    }
    struct rd_pidfd *handle = fp_get_data(fp);
    if (handle->domain != rd_linux_domain_id(p)) {
        fp_drop(p, fd, fp, 0);
        return EREMOTE;
    }
    uint64_t requested;
    error = copyin(output, &requested, sizeof(requested));
    if (error) {
        fp_drop(p, fd, fp, 0);
        return error;
    }

    /* A fresh native reference pins the exact identity while we snapshot it.
     * No native proc reference is retained by the file description. */
    proc_t target = proc_find(handle->pid);
    if (target == PROC_NULL || proc_uniqueid(target) != handle->unique ||
        rd_linux_domain_id(target) != handle->domain) {
        if (target != PROC_NULL) proc_rele(target);
        fp_drop(p, fd, fp, 0);
        return ESRCH;
    }
    kauth_cred_t cred = kauth_cred_proc_ref(target);
    struct rd_pidfd_info info = {
        .mask = core,
        .pid = rd_linux_pid_public(p, proc_getpid(target)),
        .ppid = rd_linux_pid_parent(target),
        .ruid = kauth_cred_getruid(cred), .rgid = kauth_cred_getrgid(cred),
        .euid = kauth_cred_getuid(cred), .egid = kauth_cred_getgid(cred),
        .suid = kauth_cred_getsvuid(cred), .sgid = kauth_cred_getsvgid(cred),
    };
    info.tgid = info.pid;
    info.fsuid = info.euid;
    info.fsgid = info.egid;
    kauth_cred_unref(&cred);
    proc_rele(target);
    fp_drop(p, fd, fp, 0);
    if ((requested & report_supported) && size >= sizeof(info)) {
        info.mask |= report_supported;
        info.supported_mask = core | report_supported;
    }
    error = copyout(&info, output, MIN(size, sizeof(info)));
    for (size_t offset = sizeof(info); !error && offset < size;) {
        const uint64_t zero[4] = {};
        size_t amount = MIN(sizeof(zero), size - offset);
        error = copyout(zero, output + offset, amount);
        offset += amount;
    }
    return error;
}
