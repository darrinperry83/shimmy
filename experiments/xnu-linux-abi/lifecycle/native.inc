/* Linux parent-death policy; native XNU pending bits, AST delivery and child
 * lists remain authoritative. No polling thread or synthetic parent table. */
int rd_linux_pdeath_control(proc_t p,bool set,unsigned signal,user_addr_t out)
{
    if(set&&signal>64)return EINVAL;
    if(set&&signal&&!rd_sig_native(signal))return ENOTSUP;
    proc_t parent=PROC_NULL;
    if(set&&signal)parent=proc_parentholdref(p);
    int error=0;uint32_t value=0;
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=p->p_stats?p->p_stats->ps_rd_linux:NULL;
    if(!state)error=ESRCH;
    else if(set){state->pdeath_signal=signal;state->pdeath_parent=parent?proc_uniqueid(parent):0;}
    else value=state->pdeath_signal;
    lck_spin_unlock(&rd_sigmeta_lock);
    if(parent)proc_parentdropref(parent,0);
    if(!error&&!set)error=copyout(&value,out,sizeof(value));
    return error;
}
void rd_linux_pdeath_reparent(proc_t child,proc_t parent)
{
    if(!(os_atomic_load(&child->p_ladvflag,relaxed)&P_RDXNU_LINUX))return;
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=child->p_stats?child->p_stats->ps_rd_linux:NULL;
    if(state&&state->pdeath_signal)state->pdeath_parent=proc_uniqueid(parent);
    lck_spin_unlock(&rd_sigmeta_lock);
}
/* Called at the native child-drain loop with proc_list_lock held. Take a real
 * proc reference before unlocking, and restart the native loop after delivery:
 * the child can exit or exec while the signal runs. Never signal under list or
 * metadata locks. A shadow proc's exec cleanup is not a parent death. */
bool rd_linux_pdeath_deliver_locked(proc_t parent,proc_t child)
{
    if(proc_is_shadow(parent)||child->p_stat==SZOMB||(child->p_lflag&P_LEXIT)||
        !(os_atomic_load(&child->p_ladvflag,relaxed)&P_RDXNU_LINUX))return false;
    if(proc_ref(child,true)!=child)return false;
    unsigned signal=0;
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=child->p_stats?child->p_stats->ps_rd_linux:NULL;
    if(state&&state->pdeath_signal&&state->pdeath_parent==proc_uniqueid(parent)){
        signal=state->pdeath_signal;state->pdeath_parent=0;
    }
    lck_spin_unlock(&rd_sigmeta_lock);
    if(!signal){proc_rele(child);return false;}
    proc_list_unlock();
    /* The existing native signal-post hook records the exiting parent's actual
     * identity and wakes signalfd readers alongside XNU's native signal AST. */
    psignal(child,rd_sig_native(signal));
    proc_list_lock();proc_rele(child);return true;
}
void rd_linux_pdeath_credentials(proc_t p,kauth_cred_t old,kauth_cred_t replacement)
{
    if(!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return;
    if(kauth_cred_getuid(old)==kauth_cred_getuid(replacement)&&
        kauth_cred_getgid(old)==kauth_cred_getgid(replacement))return;
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=p->p_stats?p->p_stats->ps_rd_linux:NULL;
    if(state){state->pdeath_signal=0;state->pdeath_parent=0;}
    lck_spin_unlock(&rd_sigmeta_lock);
}

/* Linux rt_sigpending reports only signals blocked in the calling thread.
 * Do not aggregate other threads' directed pending sets. */
int rd_linux_pending(struct proc *p,user_addr_t address,uint64_t size)
{
    if(size>8)return EINVAL;
    if(!size)return 0;
    proc_lock(p);
    sigset_t native=p->p_siglist|current_uthread()->uu_siglist;
    uint64_t pending=rd_virtual_pending_locked(p);
    for(unsigned signal=1;signal<32;signal++){
        int mapped=rd_sig_native(signal);
        if(mapped&&(native&sigmask(mapped)))pending|=1ULL<<(signal-1);
    }
    pending&=current_uthread()->rd_linux_mask;
    proc_unlock(p);
    return copyout(&pending,address,(size_t)size);
}
