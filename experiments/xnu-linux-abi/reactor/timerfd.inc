/* Included after the eventfd backend in kern_descrip.c. */
#include <kern/thread_call.h>
#include <kern/clock.h>
extern uint64_t rd_linux_calendar_generation;
struct rd_timespec {int64_t sec,nsec;};
struct rd_itimer {struct rd_timespec interval,value;};
struct rd_timerfd {
    struct rd_eventfd counter; /* common readiness/counter backend, offset zero */
    lck_mtx_t command;thread_call_t call;uint64_t deadline,interval;
    LIST_ENTRY(rd_timerfd) realtime_link;
    uint64_t generation;int clock;bool armed,closing,wall_absolute,cancel_on_set,cancelled;
};
static LCK_MTX_DECLARE(rd_timer_registry_lock,&rd_eventfd_locks);
static LIST_HEAD(,rd_timerfd) rd_realtime_timers;
static unsigned rd_realtime_timer_count;
/* Read the wall clock with the generation changed under its native lock. An
 * arm racing a clock step belongs to the clock value it actually observed. */
static uint64_t rd_timer_wall(uint64_t *generation)
{
    uint64_t before,after;clock_sec_t sec;clock_nsec_t nsec;
    do{before=os_atomic_load(&rd_linux_calendar_generation,acquire);
        clock_get_calendar_nanotime(&sec,&nsec);
        after=os_atomic_load(&rd_linux_calendar_generation,acquire);
    }while(before!=after);
    if(generation)*generation=after;
    if(sec>INT64_MAX/1000000000ULL)return INT64_MAX;
    uint64_t value=(uint64_t)sec*1000000000+(uint64_t)nsec;return MIN(value,(uint64_t)INT64_MAX);
}
static uint64_t rd_timer_now(struct rd_timerfd *t)
{
    if(t->wall_absolute)return rd_timer_wall(NULL);
    uint64_t ns;absolutetime_to_nanoseconds(t->clock==7?mach_continuous_time():mach_absolute_time(),&ns);return ns;
}
static void rd_timer_schedule(struct rd_timerfd *t)
{
    uint64_t ticks;
    if(t->wall_absolute){
        uint64_t now=rd_timer_wall(NULL),delay=t->deadline>now?t->deadline-now:0,delta;
        nanoseconds_to_absolutetime(delay,&delta);now=mach_absolute_time();ticks=UINT64_MAX-now<delta?UINT64_MAX:now+delta;
    }else nanoseconds_to_absolutetime(t->deadline,&ticks);
    thread_call_enter_delayed_with_leeway(t->call,NULL,ticks,0,
        THREAD_CALL_DELAY_USER_NORMAL|(t->clock==7?THREAD_CALL_CONTINUOUS:0));
}
static void rd_timer_refresh(struct rd_timerfd *t,uint64_t now)
{
    if(!t->armed||now<t->deadline)return;
    uint64_t count=1;if(t->interval)count+=(now-t->deadline)/t->interval;
    t->counter.count=UINT64_MAX-t->counter.count<count?UINT64_MAX:t->counter.count+count;
    if(t->interval&&count<=(UINT64_MAX-t->deadline)/t->interval)t->deadline+=count*t->interval;
    else t->armed=false;
    rd_eventfd_wake(&t->counter);
}
static void rd_timer_fire(thread_call_param_t first,thread_call_param_t second)
{
    (void)second;struct rd_timerfd *t=first;lck_mtx_lock(&t->counter.lock);
    if(!t->closing&&t->armed){rd_timer_refresh(t,rd_timer_now(t));if(t->armed)rd_timer_schedule(t);}
    lck_mtx_unlock(&t->counter.lock);
}
/* Native calendar notification, outside the clock spin lock. Registry ->
 * command -> counter order; readers and timer callbacks take counter only. */
void rd_linux_timer_clock_changed(void)
{
    /* Calendar initialization precedes BSD startup. No timer can exist then. */
    if(!os_atomic_load(&rd_realtime_timer_count,acquire))return;
    lck_mtx_lock(&rd_timer_registry_lock);struct rd_timerfd *t;
    LIST_FOREACH(t,&rd_realtime_timers,realtime_link){
        lck_mtx_lock(&t->command);thread_call_cancel_wait(t->call);lck_mtx_lock(&t->counter.lock);
        uint64_t generation=os_atomic_load(&rd_linux_calendar_generation,acquire);
        if(t->generation!=generation){
            t->generation=generation;
            if(t->cancel_on_set){t->cancelled=true;if(!t->counter.count)t->counter.count=1;rd_eventfd_wake(&t->counter);}
        }
        if(t->armed){rd_timer_refresh(t,rd_timer_now(t));if(t->armed)rd_timer_schedule(t);}
        lck_mtx_unlock(&t->counter.lock);lck_mtx_unlock(&t->command);
    }
    lck_mtx_unlock(&rd_timer_registry_lock);
}
static int rd_timer_read(struct fileproc *fp,struct uio *uio,int flags,vfs_context_t ctx)
{
    (void)flags;(void)ctx;if(uio_resid(uio)<8)return EINVAL;
    struct rd_timerfd *t=fp_get_data(fp);struct rd_eventfd *e=&t->counter;int error=0;uint64_t value=0;
    lck_mtx_lock(&e->lock);
    while(!e->count){
        if(fileproc_get_vflags(fp)&FPV_DRAIN){error=EBADF;break;}
        if(fp->fp_glob->fg_flag&FNONBLOCK){error=EAGAIN;break;}
        error=msleep(e,&e->lock,PWAIT|PCATCH,"linux_timerfd",0);if(error)break;
    }
    if(!error){
        if(t->cancelled){t->cancelled=false;error=ECANCELED;}
        else value=e->count;
        e->count=0;rd_eventfd_wake(e);
    }
    lck_mtx_unlock(&e->lock);return error?error:uiomove((caddr_t)&value,8,uio);
}
static int rd_timer_badwrite(struct fileproc *fp,struct uio *uio,int flags,vfs_context_t ctx)
{(void)fp;(void)uio;(void)flags;(void)ctx;return EINVAL;}
static int rd_timer_close(struct fileglob *fg,vfs_context_t ctx)
{
    (void)ctx;struct rd_timerfd *t=fg_get_data(fg);
    if(t->clock==0){lck_mtx_lock(&rd_timer_registry_lock);LIST_REMOVE(t,realtime_link);os_atomic_dec(&rd_realtime_timer_count,release);lck_mtx_unlock(&rd_timer_registry_lock);}
    lck_mtx_lock(&t->counter.lock);t->closing=true;t->armed=false;lck_mtx_unlock(&t->counter.lock);
    thread_call_cancel_wait(t->call);thread_call_free(t->call);
    lck_mtx_lock(&t->counter.lock);selthreadclear(&t->counter.select);lck_mtx_unlock(&t->counter.lock);
    lck_mtx_destroy(&t->counter.lock,&rd_eventfd_locks);lck_mtx_destroy(&t->command,&rd_eventfd_locks);
    kfree_type(struct rd_timerfd,t);return 0;
}
static int rd_timer_kqfilter(struct fileproc *fp,struct knote *kn,struct kevent_qos_s *kev)
{if(kn->kn_filter!=EVFILT_READ){knote_set_error(kn,ENOTSUP);return 0;}return rd_eventfd_kqfilter(fp,kn,kev);}
static int rd_timer_select(struct fileproc *fp,int which,void *wql,vfs_context_t ctx)
{return which==FREAD?rd_eventfd_select(fp,which,wql,ctx):0;}
static const struct fileops rd_timer_ops={.fo_type=DTYPE_RDXNU_TIMERFD,
    .fo_read=rd_timer_read,.fo_write=rd_timer_badwrite,.fo_ioctl=rd_eventfd_ioctl,
    .fo_select=rd_timer_select,.fo_close=rd_timer_close,.fo_drain=rd_eventfd_drain,.fo_kqfilter=rd_timer_kqfilter};
int rd_linux_timer_create(struct proc *p,int clock,uint32_t flags,int32_t *result)
{
    if(flags&~0x80800U)return EINVAL;
    if(clock!=0&&clock!=1&&clock!=7)return clock==0||clock==8||clock==9?ENOTSUP:EINVAL;
    struct rd_timerfd *t=kalloc_type(struct rd_timerfd,Z_WAITOK|Z_ZERO);if(!t)return ENOMEM;
    lck_mtx_init(&t->counter.lock,&rd_eventfd_locks,LCK_ATTR_NULL);
    lck_mtx_init(&t->command,&rd_eventfd_locks,LCK_ATTR_NULL);t->clock=clock;
    t->call=thread_call_allocate(rd_timer_fire,t);
    if(!t->call){lck_mtx_destroy(&t->counter.lock,&rd_eventfd_locks);lck_mtx_destroy(&t->command,&rd_eventfd_locks);kfree_type(struct rd_timerfd,t);return ENOMEM;}
    struct fileproc *fp;int fd;int error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
    if(error){thread_call_free(t->call);lck_mtx_destroy(&t->counter.lock,&rd_eventfd_locks);lck_mtx_destroy(&t->command,&rd_eventfd_locks);kfree_type(struct rd_timerfd,t);return error;}
    fp->fp_glob->fg_flag=FREAD|FWRITE|((flags&0x800)?FNONBLOCK:0);fp->fp_glob->fg_ops=&rd_timer_ops;fp_set_data(fp,t);
    if(clock==0){lck_mtx_lock(&rd_timer_registry_lock);t->generation=os_atomic_load(&rd_linux_calendar_generation,acquire);LIST_INSERT_HEAD(&rd_realtime_timers,t,realtime_link);os_atomic_inc(&rd_realtime_timer_count,release);lck_mtx_unlock(&rd_timer_registry_lock);}
    if(flags&0x80000)fp->fp_flags|=FP_CLOEXEC;
    proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);*result=fd;return 0;
}
static int rd_timer_ns(struct rd_timespec x,uint64_t *out)
{
    if(x.sec<0||x.nsec<0||x.nsec>=1000000000)return EINVAL;
    if((uint64_t)x.sec>((uint64_t)INT64_MAX-(uint64_t)x.nsec)/1000000000){*out=INT64_MAX;return 0;}
    *out=(uint64_t)x.sec*1000000000+x.nsec;return 0;
}
static struct rd_timespec rd_timer_time(uint64_t ns)
{return (struct rd_timespec){.sec=(int64_t)(ns/1000000000),.nsec=(int64_t)(ns%1000000000)};}
int rd_linux_timer_control(struct proc *p,int fd,bool set,uint32_t flags,user_addr_t address,user_addr_t old_address)
{
    if(set&&(flags&~3U))return EINVAL;
    struct rd_itimer requested={0},prior={0};uint64_t value=0,interval=0;
    if(set){if(copyin(address,&requested,sizeof(requested)))return EFAULT;
        int error=rd_timer_ns(requested.value,&value);if(!error)error=rd_timer_ns(requested.interval,&interval);if(error)return error;}
    struct fileproc *fp;int error=fp_lookup(p,fd,&fp,0);if(error)return error;
    if(fp->fp_glob->fg_ops!=&rd_timer_ops){fp_drop(p,fd,fp,0);return EINVAL;}
    struct rd_timerfd *t=fp_get_data(fp);lck_mtx_lock(&t->command);lck_mtx_lock(&t->counter.lock);
    uint64_t now=rd_timer_now(t);rd_timer_refresh(t,now);
    prior.interval=rd_timer_time(t->interval);prior.value=rd_timer_time(t->armed?t->deadline-now:0);
    bool cancelled=false;
    if(set){t->armed=false;lck_mtx_unlock(&t->counter.lock);thread_call_cancel_wait(t->call);lck_mtx_lock(&t->counter.lock);
        uint64_t generation;uint64_t wall=rd_timer_wall(&generation);
        cancelled=t->cancelled||(t->cancel_on_set&&t->generation!=generation);
        t->wall_absolute=t->clock==0&&(flags&1);t->cancel_on_set=t->wall_absolute&&(flags&2);
        t->generation=generation;t->cancelled=false;t->interval=interval;
        now=t->wall_absolute?wall:rd_timer_now(t);
        t->deadline=(flags&1)?value:(value>(uint64_t)INT64_MAX-now?(uint64_t)INT64_MAX:now+value);
        t->counter.count=0;t->armed=value!=0;
        if(t->armed){rd_timer_refresh(t,rd_timer_now(t));if(t->armed)rd_timer_schedule(t);}
        cancelled=cancelled&&t->cancel_on_set;
    }
    lck_mtx_unlock(&t->counter.lock);
    if(set){if(cancelled)error=ECANCELED;else if(old_address)error=copyout(&prior,old_address,sizeof(prior));}
    else error=copyout(&prior,address,sizeof(prior));
    lck_mtx_unlock(&t->command);fp_drop(p,fd,fp,0);return error;
}
bool rd_linux_reactor_getfl(struct proc *p,int fd,int64_t *value)
{
    struct fileproc *fp;if(fp_lookup(p,fd,&fp,0))return false;
    file_type_t type=FILEGLOB_DTYPE(fp->fp_glob);
    bool match=type==DTYPE_RDXNU_EPOLL||type==DTYPE_RDXNU_TIMERFD||type==DTYPE_RDXNU_SIGNALFD;
    if(match)*value=2|((fp->fp_glob->fg_flag&FNONBLOCK)?0x800:0);
    fp_drop(p,fd,fp,0);return match;
}
