/* Core PID view over owned domains and XNU's existing IDs. The leader maps to
 * 1; every other live member keeps its native ID. No second PID allocator. */
pid_t rd_linux_pid_public(struct proc *observer,pid_t native)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(observer);
    pid_t visible=domain&&native==domain->leader_pid?1:native;
    rd_linux_domain_release(domain);return visible;
}
pid_t rd_linux_pid_visible(struct proc *observer,struct proc *target)
{
    if(!rd_linux_domain_id(observer))return proc_getpid(target);
    return rd_linux_domain_same(observer,target)?rd_linux_pid_public(observer,proc_getpid(target)):0;
}
pid_t rd_linux_pid_parent(struct proc *p)
{
    if(!rd_linux_domain_id(p))return proc_ppid(p);
    if(rd_linux_domain_leader(p))return 0;
    proc_t parent=proc_parent(p);if(parent==PROC_NULL)return 0;
    pid_t pid=rd_linux_pid_visible(p,parent);proc_rele(parent);return pid;
}
proc_t rd_linux_pid_resolve(struct proc *p,pid_t visible)
{
    if(visible<=0)return PROC_NULL;
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    if(!domain)return proc_find(visible);
    if(visible!=1&&visible==domain->leader_pid){rd_linux_domain_release(domain);return PROC_NULL;}
    proc_t target=proc_find(visible==1?domain->leader_pid:visible);
    if(target!=PROC_NULL&&(!rd_linux_domain_same(p,target)||
        (visible==1&&proc_uniqueid(target)!=domain->identity))){proc_rele(target);target=PROC_NULL;}
    rd_linux_domain_release(domain);return target;
}
int rd_linux_pid_selector(struct proc *p,pid_t visible,pid_t *native,bool wait)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);int error=0;
    *native=visible;
    if(domain){
        if(visible==1)*native=domain->leader_pid;
        else if(visible==domain->leader_pid)error=wait?ECHILD:ESRCH;
        else if(visible<0&&(!wait||visible!=-1))error=ENOTSUP;
    }
    rd_linux_domain_release(domain);return error;
}
bool rd_linux_pid_signal_supported(struct proc *target,int signal)
{
    if(!signal||!rd_linux_domain_leader(target))return true;
    /* Caught Linux signal frames and full init signal immunity remain pending.
     * Limit leader delivery to ignored or actually blocked signals, which the
     * qualified signalfd path consumes. Never accidentally apply Darwin's
     * terminating default action to a Linux-domain init. */
    proc_lock(target);bool safe=SIGACTION(target,signal)==SIG_IGN;
    struct uthread *thread;
    TAILQ_FOREACH(thread,&target->p_uthlist,uu_list)if(thread->uu_sigmask&sigmask(signal))safe=true;
    proc_unlock(target);return safe;
}
