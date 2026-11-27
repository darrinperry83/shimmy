/* Blocked process-directed Linux signals without a BSD signal number.
 * XNU owns credentials, proc lifetime, sleep/wake and kqueue notification.
 * Unblocked delivery/handlers and group sends remain explicitly unsupported. */
static uint64_t rd_virtual_pending(struct rd_linux_proc_state *state)
{
    if(!state)return 0;
    uint64_t pending=state->queued_fallback;
    for(unsigned i=0;i<state->queued_count;i++)pending|=1ULL<<(state->queued[i].signal-1);
    return pending;
}
static uint64_t rd_virtual_pending_locked(proc_t p)
{
    lck_spin_lock(&rd_sigmeta_lock);
    uint64_t pending=rd_virtual_pending(p->p_stats?p->p_stats->ps_rd_linux:NULL);
    lck_spin_unlock(&rd_sigmeta_lock);return pending;
}
/* Called with the native signal lock; take the oldest record of this number. */
static bool rd_virtual_take_locked(proc_t p,unsigned signal,struct rd_sig_record *record)
{
    bool taken=false;lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=p->p_stats?p->p_stats->ps_rd_linux:NULL;
    if(state){
        for(unsigned i=0;i<state->queued_count;i++)if(state->queued[i].signal==signal){
            struct rd_signal_meta meta=state->queued[i].meta;
            record->signo=signal;record->pid=meta.pid;record->uid=meta.uid;record->code=meta.code;
            state->queued_count--;memmove(&state->queued[i],&state->queued[i+1],(state->queued_count-i)*sizeof(state->queued[0]));
            taken=true;break;
        }
        if(!taken&&(state->queued_fallback&(1ULL<<(signal-1)))){
            state->queued_fallback&=~(1ULL<<(signal-1));record->signo=signal;taken=true;
        }
    }
    lck_spin_unlock(&rd_sigmeta_lock);return taken;
}
void rd_linux_signal_exec_transfer(proc_t source,proc_t replacement)
{
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *old=source->p_stats?source->p_stats->ps_rd_linux:NULL;
    struct rd_linux_proc_state *target=replacement->p_stats?replacement->p_stats->ps_rd_linux:NULL;
    if(old&&target){target->queued_count=old->queued_count;target->queued_fallback=old->queued_fallback;
        memcpy(target->queued,old->queued,sizeof(target->queued));}
    lck_spin_unlock(&rd_sigmeta_lock);
}
int rd_linux_signal_mask_set(proc_t p,uint64_t mask,bool native)
{
    if(p!=current_proc())return EINVAL;
    mask&=~((1ULL<<8)|(1ULL<<18));int error=0;proc_lock(p);
    /* Until queued handler/default delivery is implemented, refuse to remove
     * a pending blocked signal from the mask instead of losing that signal. */
    if(rd_virtual_pending_locked(p)&~mask)error=ENOTSUP;
    else{
        current_uthread()->rd_linux_mask=mask;
        if(native){sigset_t mapped=0;
            for(unsigned i=1;i<32;i++)if(rd_sig_native(i)&&(mask&(1ULL<<(i-1))))mapped|=sigmask(rd_sig_native(i));
            current_uthread()->uu_sigmask=mapped&~sigcantmask;}
    }
    proc_unlock(p);return error;
}
int rd_linux_queue_signal(proc_t caller,proc_t target,unsigned signal)
{
    if(!signal||signal>64||rd_sig_native(signal))return EINVAL;
    if(!(os_atomic_load(&target->p_ladvflag,relaxed)&P_RDXNU_LINUX))return ENOTSUP;
    /* Use the native permission/MAC check against the already-held target.
     * A second PID lookup could wait for exec while our outer reference is
     * itself preventing that exec from completing its reference drain. */
    if(!cansignal(caller,kauth_cred_get(),target,0))return EPERM;
    int error=0;
    struct rd_signal_meta meta={.pid=proc_getpid(caller),.uid=kauth_getruid(),.code=0};
    proc_lock(target);struct uthread *ut=TAILQ_FIRST(&target->p_uthlist);
    if(!ut||TAILQ_NEXT(ut,uu_list)||!(ut->rd_linux_mask&(1ULL<<(signal-1)))){proc_unlock(target);return ENOTSUP;}
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=target->p_stats?target->p_stats->ps_rd_linux:NULL;
    if(!state)error=ESRCH;
    else if(signal>=32||!(rd_virtual_pending(state)&(1ULL<<(signal-1)))){
        if(state->queued_count<RD_LINUX_SIGNAL_QUEUE_MAX){
            unsigned index=state->queued_count++;
            state->queued[index].signal=signal;state->queued[index].meta=meta;
            state->queued_fallback&=~(1ULL<<(signal-1));
        }else if(!(rd_virtual_pending(state)&(1ULL<<(signal-1)))){
            /* Linux kill may lose siginfo under queue pressure but must leave
             * a pending signal; unlike sigqueue it cannot fail with EAGAIN. */
            state->queued_fallback|=1ULL<<(signal-1);
        }
    }
    lck_spin_unlock(&rd_sigmeta_lock);
    if(!error){proc_knote(target,RD_NOTE_SIGNAL_READY|0x100L|signal);wakeup(&target->p_siglist);}
    proc_unlock(target);return error;
}
