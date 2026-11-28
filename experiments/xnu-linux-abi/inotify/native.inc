/* Bounded inotify objects with native descriptors, wait queues and knotes.
 * Owned cgroup.events IN_MODIFY and native non-directory IN_CLOSE watches. */
#include <sys/select.h>
#include <sys/namei.h>
#include <sys/eventvar.h>
#include <sys/ioctl.h>
#include <libkern/section_keywords.h>
#define RD_INO_WATCHES 256
#define RD_INO_EVENTS 256
struct rd_ino_event {int32_t wd;uint32_t mask,cookie,length;};
_Static_assert(sizeof(struct rd_ino_event)==16,"Linux inotify event");
struct rd_ino_record {struct rd_ino_event event;char name[256];};
struct rd_inotify;
struct rd_ino_watch {
    LIST_ENTRY(rd_ino_watch) link;
    struct rd_ino_watch *retired;
    struct rd_inotify *owner;
    struct rd_linux_domain *domain;
    vnode_t vnode;
    uint64_t group,epoch,generation;
    uint32_t mask;int wd;unsigned slot;
};
struct rd_inotify {
    lck_mtx_t lock;struct selinfo select;
    unsigned head,count,bytes;bool overflow;int next_wd;
    struct rd_ino_record *events;
    struct rd_ino_watch *watches[RD_INO_WATCHES];
};
static LCK_GRP_DECLARE(rd_ino_group,"rd_linux_inotify");
static LCK_MTX_DECLARE(rd_ino_registry_lock,&rd_ino_group);
static LIST_HEAD(,rd_ino_watch) rd_ino_watches;
static uint64_t rd_ino_vnode_watches;
static void rd_ino_wake(struct rd_inotify *object)
{wakeup(object);selwakeup(&object->select);KNOTE(&object->select.si_note,1);}
/* Caller holds object->lock. Consecutive identical unread events coalesce. */
static void rd_ino_push_named(struct rd_inotify *object,int wd,uint32_t mask,uint32_t cookie,const char *name,unsigned length)
{
    struct rd_ino_record record={.event={.wd=wd,.mask=mask,.cookie=cookie}};
    if(name&&length){if(length>255)return;memcpy(record.name,name,length);record.event.length=(length+1+15)&~15U;}
    if(object->count){struct rd_ino_record *last=&object->events[(object->head+object->count-1)%RD_INO_EVENTS];
        if(!memcmp(last,&record,sizeof(record)))return;}
    if(object->count>=RD_INO_EVENTS-1){
        if(object->overflow)return;memset(&record,0,sizeof(record));record.event.wd=-1;record.event.mask=0x4000;object->overflow=true;
    }
    object->events[(object->head+object->count)%RD_INO_EVENTS]=record;
    object->count++;object->bytes+=sizeof(record.event)+record.event.length;rd_ino_wake(object);
}
static void rd_ino_push(struct rd_inotify *object,int wd,uint32_t mask)
{rd_ino_push_named(object,wd,mask,0,NULL,0);}
/* Registry -> object lock order. Retired domain references are dropped only
 * after releasing the registry, because their native resources can close. */
static void rd_ino_retire(struct rd_ino_watch *watch,uint32_t cause,bool ignored,struct rd_ino_watch **retired)
{
    struct rd_inotify *object=watch->owner;
    LIST_REMOVE(watch,link);object->watches[watch->slot]=NULL;
    if(watch->vnode)os_atomic_dec(&rd_ino_vnode_watches,relaxed);
    lck_mtx_lock(&object->lock);
    if(cause)rd_ino_push(object,watch->wd,cause);
    if(ignored)rd_ino_push(object,watch->wd,0x8000);
    lck_mtx_unlock(&object->lock);
    watch->retired=*retired;*retired=watch;
}
static void rd_ino_free_retired(struct rd_ino_watch *watch)
{
    while(watch){struct rd_ino_watch *next=watch->retired;
        if(watch->vnode)vnode_rele_ext(watch->vnode,O_EVTONLY,0);
        rd_linux_domain_release(watch->domain);kfree_type(struct rd_ino_watch,watch);watch=next;}
}
/* vn_close holds an iocount. Watch references use O_EVTONLY: they preserve
 * identity without keeping a mount busy or counting as a terminal opener.
 * Reclaim runs with the vnode unlocked, before its identity is destroyed. */
void rd_linux_inotify_vnode_close(vnode_t vp,int flags)
{
    if(!os_atomic_load(&rd_ino_vnode_watches,relaxed))return;
    uint32_t event=(flags&FWRITE)?8:16;
    struct rd_ino_watch *watch,*next,*retired=NULL;
    lck_mtx_lock(&rd_ino_registry_lock);
    LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(watch->vnode==vp&&(watch->mask&event)){
        lck_mtx_lock(&watch->owner->lock);rd_ino_push(watch->owner,watch->wd,event);lck_mtx_unlock(&watch->owner->lock);
        if(watch->mask&0x80000000U)rd_ino_retire(watch,0,true,&retired);
    }
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
void rd_linux_inotify_vnode_reclaim(vnode_t vp)
{
    if(!os_atomic_load(&rd_ino_vnode_watches,relaxed))return;
    mount_t mp=vnode_mount(vp);uint32_t cause=mp&&vfs_isunmount(mp)?0x2000:0;
    struct rd_ino_watch *watch,*next,*retired=NULL;
    lck_mtx_lock(&rd_ino_registry_lock);
    LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(watch->vnode==vp)rd_ino_retire(watch,cause,true,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
void rd_linux_inotify_cgroup_changed(struct rd_linux_domain *domain)
{
    struct rd_ino_watch *watch,*next,*retired=NULL;
    lck_mtx_lock(&rd_ino_registry_lock);
    LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(!watch->vnode&&watch->domain==domain){
        struct rd_cg_tree *tree=domain->cgroup;lck_mtx_lock(&tree->lock);
        struct rd_cg_group *group=rd_cg_find(tree,watch->group);
        bool gone=!group||group->removed;uint64_t generation=group?group->event_generation:0;
        lck_mtx_unlock(&tree->lock);
        if(gone){rd_ino_retire(watch,0,true,&retired);continue;}
        if(generation==watch->generation)continue;watch->generation=generation;
        lck_mtx_lock(&watch->owner->lock);rd_ino_push(watch->owner,watch->wd,2);lck_mtx_unlock(&watch->owner->lock);
        if(watch->mask&0x80000000U)rd_ino_retire(watch,0,true,&retired);
    }
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
void rd_linux_inotify_cgroup_unmount(struct rd_linux_domain *domain,uint64_t epoch)
{
    struct rd_ino_watch *watch,*next,*retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
    LIST_FOREACH_SAFE(watch,&rd_ino_watches,link,next)if(!watch->vnode&&watch->domain==domain&&watch->epoch==epoch)rd_ino_retire(watch,0x2000,true,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
}
static int rd_ino_read(struct fileproc *fp,struct uio *uio,int flags,vfs_context_t ctx)
{
    (void)flags;(void)ctx;struct rd_inotify *object=fp_get_data(fp);bool first=true;int error=0;
    for(;;){
        lck_mtx_lock(&object->lock);
        while(!object->count){
            if(!first){lck_mtx_unlock(&object->lock);return 0;}
            if(fileproc_get_vflags(fp)&FPV_DRAIN){error=EBADF;break;}
            if(fp->fp_glob->fg_flag&FNONBLOCK){error=EAGAIN;break;}
            error=msleep(object,&object->lock,PWAIT|PCATCH,"linux_inotify",0);if(error)break;
        }
        if(error){lck_mtx_unlock(&object->lock);return error;}
        struct rd_ino_record *record=&object->events[object->head];
        size_t bytes=sizeof(record->event)+record->event.length;
        if(uio_resid(uio)<bytes){lck_mtx_unlock(&object->lock);return first?EINVAL:0;}
        error=uiomove((caddr_t)record,(int)bytes,uio);
        if(error){lck_mtx_unlock(&object->lock);return error;}
        if(record->event.mask==0x4000)object->overflow=false;
        object->head=(object->head+1)%RD_INO_EVENTS;object->count--;object->bytes-=(unsigned)bytes;
        rd_ino_wake(object);lck_mtx_unlock(&object->lock);first=false;
        if(!uio_resid(uio))return 0;
    }
}
static int rd_ino_write(struct fileproc *fp,struct uio *uio,int flags,vfs_context_t ctx)
{(void)fp;(void)uio;(void)flags;(void)ctx;return EBADF;}
static int rd_ino_ioctl(struct fileproc *fp,u_long command,caddr_t data,vfs_context_t ctx)
{
    (void)ctx;if(command==FIONBIO)return 0;if(command!=FIONREAD)return ENOTTY;
    struct rd_inotify *object=fp_get_data(fp);lck_mtx_lock(&object->lock);*(int *)(void *)data=(int)object->bytes;lck_mtx_unlock(&object->lock);return 0;
}
static int rd_ino_select(struct fileproc *fp,int which,void *wql,vfs_context_t ctx)
{
    struct rd_inotify *object=fp_get_data(fp);lck_mtx_lock(&object->lock);int ready=which==FREAD&&object->count;
    if(!ready&&which==FREAD)selrecord(vfs_context_proc(ctx),&object->select,wql);lck_mtx_unlock(&object->lock);return ready;
}
static int rd_ino_drain(struct fileproc *fp,vfs_context_t ctx)
{(void)ctx;struct rd_inotify *object=fp_get_data(fp);lck_mtx_lock(&object->lock);rd_ino_wake(object);lck_mtx_unlock(&object->lock);return 0;}
static int rd_ino_close(struct fileglob *fg,vfs_context_t ctx)
{
    (void)ctx;struct rd_inotify *object=fg_get_data(fg);struct rd_ino_watch *retired=NULL;lck_mtx_lock(&rd_ino_registry_lock);
    for(unsigned i=0;i<RD_INO_WATCHES;i++)if(object->watches[i])rd_ino_retire(object->watches[i],0,false,&retired);
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);
    lck_mtx_lock(&object->lock);selthreadclear(&object->select);lck_mtx_unlock(&object->lock);
    lck_mtx_destroy(&object->lock,&rd_ino_group);kfree_type(struct rd_ino_record,RD_INO_EVENTS,object->events);kfree_type(struct rd_inotify,object);return 0;
}
static int rd_ino_ready(struct knote *kn,struct kevent_qos_s *event)
{struct rd_inotify *object=knote_kn_hook_get_raw(kn);int ready=object->count!=0;if(ready&&event)knote_fill_kevent(kn,event,(int64_t)object->bytes);return ready;}
static int rd_ino_event(struct knote *kn,long hint){(void)hint;return rd_ino_ready(kn,NULL);}
static void rd_ino_detach(struct knote *kn)
{struct rd_inotify *object=knote_kn_hook_get_raw(kn);lck_mtx_lock(&object->lock);KNOTE_DETACH(&object->select.si_note,kn);lck_mtx_unlock(&object->lock);}
static int rd_ino_process(struct knote *kn,struct kevent_qos_s *event)
{struct rd_inotify *object=knote_kn_hook_get_raw(kn);lck_mtx_lock(&object->lock);int ready=rd_ino_ready(kn,event);lck_mtx_unlock(&object->lock);return ready;}
static int rd_ino_touch(struct knote *kn,struct kevent_qos_s *event){(void)event;return rd_ino_process(kn,NULL);}
SECURITY_READ_ONLY_EARLY(struct filterops) rd_inotify_filtops={.f_isfd=1,.f_detach=rd_ino_detach,.f_event=rd_ino_event,.f_touch=rd_ino_touch,.f_process=rd_ino_process};
static int rd_ino_kqfilter(struct fileproc *fp,struct knote *kn,struct kevent_qos_s *event)
{
    (void)event;if(kn->kn_filter!=EVFILT_READ){knote_set_error(kn,ENOTSUP);return 0;}
    struct rd_inotify *object=fp_get_data(fp);lck_mtx_lock(&object->lock);kn->kn_filtid=EVFILTID_RDXNU_INOTIFY;knote_kn_hook_set_raw(kn,object);
    KNOTE_ATTACH(&object->select.si_note,kn);int ready=rd_ino_ready(kn,NULL);lck_mtx_unlock(&object->lock);return ready;
}
static const struct fileops rd_ino_ops={.fo_type=DTYPE_RDXNU_INOTIFY,.fo_read=rd_ino_read,.fo_write=rd_ino_write,.fo_ioctl=rd_ino_ioctl,.fo_select=rd_ino_select,.fo_close=rd_ino_close,.fo_drain=rd_ino_drain,.fo_kqfilter=rd_ino_kqfilter};
int rd_linux_inotify_create(proc_t p,uint32_t flags,int32_t *result)
{
    if(flags&~0x80800U)return EINVAL;struct rd_inotify *object=kalloc_type(struct rd_inotify,Z_WAITOK|Z_ZERO);if(!object)return ENOMEM;
    object->events=kalloc_type(struct rd_ino_record,RD_INO_EVENTS,Z_WAITOK|Z_ZERO);
    if(!object->events){kfree_type(struct rd_inotify,object);return ENOMEM;}
    lck_mtx_init(&object->lock,&rd_ino_group,LCK_ATTR_NULL);object->next_wd=1;struct fileproc *fp=NULL;int fd=0;
    int error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
    if(error){lck_mtx_destroy(&object->lock,&rd_ino_group);kfree_type(struct rd_ino_record,RD_INO_EVENTS,object->events);kfree_type(struct rd_inotify,object);return error;}
    fp->fp_glob->fg_flag=FREAD|((flags&0x800)?FNONBLOCK:0);fp->fp_glob->fg_ops=&rd_ino_ops;fp_set_data(fp,object);if(flags&0x80000)fp->fp_flags|=FP_CLOEXEC;
    proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);*result=fd;return 0;
}
int rd_linux_inotify_watch(proc_t p,int fd,user_addr_t path,uint32_t mask,int32_t *result)
{
    struct fileproc *fp=NULL;int error=fp_lookup(p,fd,&fp,0);if(error)return error;
    if(fp->fp_glob->fg_ops!=&rd_ino_ops){fp_drop(p,fd,fp,0);return EINVAL;}
    if(!(mask&0xfff)){error=EINVAL;goto out;}
    if(mask&~0xf3000fdaU){error=ENOTSUP;goto out;}
    struct nameidata nd;vfs_context_t ctx=vfs_context_current();
    NDINIT(&nd,LOOKUP,OP_LOOKUP,(mask&0x2000000U)?NOFOLLOW:FOLLOW,UIO_USERSPACE,path,ctx);
    error=namei(&nd);if(error)goto out;
    vnode_t vp=nd.ni_vp;struct rd_ino_watch *fresh=NULL;struct rd_linux_domain *domain=NULL;bool node_ref=false;
    if((mask&0x1000000U)&&!vnode_isdir(vp)){error=ENOTDIR;goto put;}
    error=vnode_authorize(vp,NULL,KAUTH_VNODE_READ_DATA,ctx);if(error)goto put;
    fresh=kalloc_type(struct rd_ino_watch,Z_WAITOK|Z_ZERO);if(!fresh){error=ENOMEM;goto put;}
    uint64_t group=0,epoch=0,generation=0;
    bool native=strcmp(vnode_mount(vp)->mnt_vfsstat.f_fstypename,"rdcgroup")!=0;
    if(native){
        if(!vnode_isreg(vp)&&!vnode_ischr(vp)&&!vnode_isdir(vp))error=ENOTSUP;
        else if(vnode_isdir(vp)&&((mask&0xfff)&~0xfc0U))error=ENOTSUP;
        else if(!vnode_isdir(vp)&&((mask&0xfff)&~0xc1aU))error=ENOTSUP;
        else{
            domain=rd_linux_domain_hold(p);error=domain?vnode_ref_ext(vp,O_EVTONLY,0):EPERM;
            node_ref=!error;
        }
    }else if((mask&0xfff)!=2)error=ENOTSUP;
    struct rd_inotify *object=fp_get_data(fp);lck_mtx_lock(&rd_ino_registry_lock);
    if(!native&&!error)error=rd_linux_inotify_cgroup_snapshot(vp,&domain,&group,&epoch,&generation,ctx);
    if(!error){
        unsigned slot=0;struct rd_ino_watch *existing=NULL;
        for(unsigned i=0;i<RD_INO_WATCHES;i++)if(object->watches[i]&&
            (native?object->watches[i]->vnode==vp:(!object->watches[i]->vnode&&object->watches[i]->domain==domain&&object->watches[i]->group==group&&object->watches[i]->epoch==epoch))){existing=object->watches[i];break;}
        if(existing){if(mask&0x10000000U)error=EEXIST;else{existing->mask=(mask&0x20000000U)?existing->mask|mask:mask;*result=existing->wd;}}
        else{
            for(;slot<RD_INO_WATCHES&&object->watches[slot];slot++){}
            if(slot==RD_INO_WATCHES||object->next_wd==INT_MAX)error=ENOSPC;
            else{fresh->owner=object;fresh->domain=domain;domain=NULL;fresh->group=group;fresh->epoch=epoch;fresh->generation=generation;fresh->mask=mask;fresh->wd=object->next_wd++;fresh->slot=slot;
                if(native){fresh->vnode=vp;node_ref=false;os_atomic_inc(&rd_ino_vnode_watches,relaxed);}
                object->watches[slot]=fresh;LIST_INSERT_HEAD(&rd_ino_watches,fresh,link);*result=fresh->wd;fresh=NULL;}
        }
    }
    lck_mtx_unlock(&rd_ino_registry_lock);if(node_ref)vnode_rele_ext(vp,O_EVTONLY,0);if(domain)rd_linux_domain_release(domain);if(fresh)kfree_type(struct rd_ino_watch,fresh);
put:vnode_put(vp);nameidone(&nd);
out:fp_drop(p,fd,fp,0);return error;
}
int rd_linux_inotify_remove(proc_t p,int fd,int wd)
{
    struct fileproc *fp=NULL;int error=fp_lookup(p,fd,&fp,0);if(error)return error;
    if(fp->fp_glob->fg_ops!=&rd_ino_ops){fp_drop(p,fd,fp,0);return EINVAL;}
    struct rd_inotify *object=fp_get_data(fp);struct rd_ino_watch *retired=NULL;error=EINVAL;lck_mtx_lock(&rd_ino_registry_lock);
    for(unsigned i=0;i<RD_INO_WATCHES;i++)if(object->watches[i]&&object->watches[i]->wd==wd){rd_ino_retire(object->watches[i],0,true,&retired);error=0;break;}
    lck_mtx_unlock(&rd_ino_registry_lock);rd_ino_free_retired(retired);fp_drop(p,fd,fp,0);return error;
}
bool rd_linux_inotify_getfl(proc_t p,int fd,int64_t *result)
{
    struct fileproc *fp=NULL;if(fp_lookup(p,fd,&fp,0))return false;bool match=fp->fp_glob->fg_ops==&rd_ino_ops;
    if(match)*result=(fp->fp_glob->fg_flag&FNONBLOCK)?0x800:0;fp_drop(p,fd,fp,0);return match;
}
