/* Process-facing PID projection. Inner PID 1 is an existing XNU process;
 * its descendants retain native numeric IDs over their native lifetime. */
pid_t rd_linux_pid_public(proc_t observer,pid_t native)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *caller=rd_domain_binding_locked(proc_uniqueid(observer));
    pid_t visible=native;
    if(caller&&native>0)
        visible=native==caller->pid ? rd_pidns_project_locked(caller->domain,caller->pid_ns,caller) :
            rd_pidns_number_locked(caller->domain,caller->pid_ns,native);
    lck_spin_unlock(&rd_linux_domain_lock);
    return visible;
}

pid_t rd_linux_pid_visible(proc_t observer,proc_t target)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *caller=rd_domain_binding_locked(proc_uniqueid(observer));
    pid_t visible=proc_getpid(target);
    if(caller)
        visible=rd_pidns_project_locked(caller->domain,caller->pid_ns,
            rd_domain_binding_locked(proc_uniqueid(target)));
    lck_spin_unlock(&rd_linux_domain_lock);
    return visible;
}

pid_t rd_linux_pid_parent(proc_t p)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    if(!domain)return proc_ppid(p);
    struct rd_pidns *view=rd_pidns_hold(p);
    pid_t pid=rd_pidns_parent_in_view(domain,view,p);
    rd_pidns_release(view);rd_linux_domain_release(domain);
    return pid;
}

proc_t rd_linux_pid_resolve(proc_t p,pid_t visible)
{
    if(visible<=0)return PROC_NULL;
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    if(!domain)return proc_find(visible);
    struct rd_pidns *view=rd_pidns_hold(p);
    proc_t target=rd_pidns_resolve(domain,view,visible);
    rd_pidns_release(view);rd_linux_domain_release(domain);
    return target;
}

int rd_linux_pid_selector(proc_t p,pid_t visible,pid_t *native,bool wait)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *caller=rd_domain_binding_locked(proc_uniqueid(p));
    int error=0;
    *native=visible;
    if(caller){
        if(visible>0){
            *native=rd_pidns_native_pid_locked(caller->domain,caller->pid_ns,visible);
            if(!*native)error=wait?ECHILD:ESRCH;
        }else if(visible<0&&(!wait||visible!=-1))error=ENOTSUP;
    }
    lck_spin_unlock(&rd_linux_domain_lock);
    return error;
}

bool rd_linux_pid_signal_supported(struct proc *target,int signal)
{
    if(!signal||!rd_pidns_init(target))return true;
    proc_t sender=current_proc();
    if((signal==SIGKILL||signal==SIGSTOP)&&!rd_pidns_same(sender,target)&&
        rd_linux_pid_visible(sender,target)>0)return true;
    /* Caught, ignored and blocked signals can reach the Linux init leader.
     * Limit leader delivery to ignored or actually blocked signals, which the
     * qualified signalfd path consumes. Never accidentally apply Darwin's
     * terminating default action to a Linux-domain init. */
    proc_lock(target);bool safe=SIGACTION(target,signal)!=SIG_DFL;
    struct uthread *thread;
    TAILQ_FOREACH(thread,&target->p_uthlist,uu_list)if(thread->uu_sigmask&sigmask(signal))safe=true;
    proc_unlock(target);return safe;
}
