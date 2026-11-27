/* eventfd2 and bounded ppoll; native fileglob/kqueue own state and wakeups. */
bool rd_linux_eventfd_getfl(struct proc *,int,int64_t *);
int rd_linux_eventfd(struct proc *,uint32_t,uint32_t,int32_t *);
static int64_t rd_linux_events(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    uint64_t a0=get_saved_state_reg(state,0),a1=get_saved_state_reg(state,1);
    uint64_t a2=get_saved_state_reg(state,2),a3=get_saved_state_reg(state,3);
    int32_t result=0;int error;
    if(nr==19){error=rd_linux_eventfd(p,(uint32_t)a0,(uint32_t)a1,&result);}
    else{
        if(a1>128)return -22;
        struct uthread *ut=current_uthread();uint64_t mask=0,old_mask=ut->rd_linux_mask;
        if(a3){
            if(get_saved_state_reg(state,4)!=8)return -22;
            if(copyin(a3,&mask,sizeof(mask)))return -14;
            mask&=~((1ULL<<8)|(1ULL<<18));
            /* Unmapped signals have blocked-queue support only. Their mask
             * must remain unchanged until asynchronous delivery is supported. */
            if((mask^old_mask)&~rd_linux_mask_from_native(~(sigset_t)0))return -95;
        }
        struct {int64_t sec,nsec;} timeout={0,0};int milliseconds=-1;
        uint64_t requested=0,start=0;
        if(a2){
            if(copyin(a2,&timeout,sizeof(timeout)))return -14;
            if(timeout.sec<0||timeout.nsec<0||timeout.nsec>=1000000000)return -22;
            if(timeout.sec>INT32_MAX/1000)return -95;
            requested=timeout.sec*1000000000ULL+timeout.nsec;
            uint64_t ms=(requested+999999)/1000000;
            if(ms>INT32_MAX)return -95;
            milliseconds=(int)ms;absolutetime_to_nanoseconds(mach_absolute_time(),&start);
        }
        struct poll_nocancel_args args={};args.fds=a0;args.nfds=(unsigned)a1;args.timeout=milliseconds;
        bool pending=false;
        if(a3){
            proc_lock(p);ut->uu_oldmask=ut->uu_sigmask;ut->uu_flag|=UT_SAS_OLDMASK;
            ut->rd_linux_saved_mask=old_mask;ut->rd_linux_saved_mask_valid=1;
            ut->rd_linux_mask=mask;ut->uu_sigmask=rd_linux_mask_native(mask);
            pending=SHOULDissignal(p,ut)!=0;proc_unlock(p);signal_setast(current_thread());
            /* An already-pending blocked signal may have consumed its native
             * abort notification before this syscall. Scan readiness without
             * sleeping; otherwise report EINTR with the temporary mask active.
             * Subsequent native signal posts see that active mask and wake the
             * abort-safe native wait in the ordinary way. */
            if(pending)args.timeout=0;
        }
        error=poll_nocancel(p,&args,&result);
        if(pending&&!error&&!result)error=EINTR;
        if(a3&&error!=EINTR&&error!=ERESTART){
            proc_lock(p);ut->uu_sigmask=ut->uu_oldmask;ut->uu_oldmask=0;ut->uu_flag&=~UT_SAS_OLDMASK;
            ut->rd_linux_mask=old_mask;ut->rd_linux_saved_mask_valid=0;proc_unlock(p);signal_setast(current_thread());
        }
        if(a2 && (!error||error==EINTR||error==ERESTART)){
            uint64_t end=0;absolutetime_to_nanoseconds(mach_absolute_time(),&end);
            uint64_t left=end-start<requested?requested-(end-start):0;
            timeout.sec=left/1000000000;timeout.nsec=left%1000000000;
            if(copyout(&timeout,a2,sizeof(timeout)))error=EFAULT;
        }
    }
    if(error==ERESTART)error=EINTR;
    return error?-rd_linux_errno(error):result;
}
