/* Only current-thread sends in the existing single-thread process contract.
 * XNU owns pending bits, masks, dispositions, AST delivery and termination. */
int rd_linux_self_tgkill(proc_t p,int tgid,int tid,int signal)
{
    if(tgid<=0||tid<=0||signal<0||signal>64)return EINVAL;
    pid_t self=rd_linux_pid_public(p,proc_getpid(p));
    if(tgid!=self||tid!=self)return ENOTSUP;
    proc_lock(p);struct uthread *ut=TAILQ_FIRST(&p->p_uthlist);
    bool single=ut==current_uthread()&&!TAILQ_NEXT(ut,uu_list);
    proc_unlock(p);if(!single)return ENOTSUP;
    if(!signal)return 0;
    int native=rd_sig_native((unsigned)signal);if(!native)return ENOTSUP;
    /* Keep the explicit domain-init default-action boundary until Linux init
     * signal semantics have been implemented. No accidental native init kill. */
    if(!rd_linux_pid_signal_supported(p,native))return ENOTSUP;
    psignal_uthread(current_thread(),native);return 0;
}
/* Caller holds the native proc signal lock, as does the publication hook. */
void rd_linux_signal_consume_info(proc_t p,unsigned signal,struct rd_signal_meta *out)
{
    lck_spin_lock(&rd_sigmeta_lock);
    struct rd_linux_proc_state *state=p->p_stats?p->p_stats->ps_rd_linux:NULL;
    if(state&&signal<32){*out=state->signals[signal];state->signals[signal]=(struct rd_signal_meta){0};}
    lck_spin_unlock(&rd_sigmeta_lock);
}
