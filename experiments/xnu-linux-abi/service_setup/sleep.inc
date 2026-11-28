/* Linux relative sleeps and monotonic absolute deadlines over XNU's native
 * interruptible wait. A successful call really waits; no busy loop or timer fd. */
int rd_linux_nanosleep(int clock,int flags,user_addr_t request,user_addr_t remaining)
{
    if(clock!=0&&clock!=1)return clock<0||clock>11?EINVAL:ENOTSUP;
    if(flags&~1)return EINVAL;
    if(flags&&clock==0)return ENOTSUP; /* Needs calendar-change wakeups. */
    struct {int64_t sec,nsec;} duration;
    int error=copyin(request,&duration,sizeof(duration));if(error)return error;
    if(duration.sec<0||duration.nsec<0||duration.nsec>=NSEC_PER_SEC)return EINVAL;
    if((uint64_t)duration.sec>(UINT64_MAX-duration.nsec)/NSEC_PER_SEC)return ENOTSUP;
    uint64_t wanted=(uint64_t)duration.sec*NSEC_PER_SEC+duration.nsec;
    uint64_t now=mach_absolute_time(),ns=0;absolutetime_to_nanoseconds(now,&ns);
    if(flags){if(wanted<=ns)return 0;wanted-=ns;}
    if(!wanted)return 0;
    uint64_t delta;nanoseconds_to_absolutetime(wanted,&delta);
    uint64_t rounded=0;absolutetime_to_nanoseconds(delta,&rounded);
    if(rounded<wanted){if(delta==UINT64_MAX)return ENOTSUP;delta++;}
    if(!delta||delta>UINT64_MAX-now)return ENOTSUP;
    uint64_t deadline=now+delta;
    do{error=msleep1(current_thread(),NULL,PCATCH,"rdnanosleep",deadline);}
    while(!error&&mach_absolute_time()<deadline);
    if(error==EWOULDBLOCK)return 0;
    if(error==ERESTART)error=EINTR;
    if(error==EINTR&&!flags&&remaining){
        now=mach_absolute_time();uint64_t left=0;
        if(now<deadline)absolutetime_to_nanoseconds(deadline-now,&left);
        duration.sec=left/NSEC_PER_SEC;duration.nsec=left%NSEC_PER_SEC;
        if(copyout(&duration,remaining,sizeof(duration)))return EFAULT;
    }
    return error;
}
