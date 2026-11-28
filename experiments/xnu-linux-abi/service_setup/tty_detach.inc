/* Called with the real native tty locked. Linux TIOCNOTTY preserves open
 * files and line discipline; it is not revoke(), close() or a tty reset. */
static int rd_linux_tty_detach(proc_t p,struct tty *tp)
{
    TTY_LOCK_OWNED(tp);
    struct session *session;struct pgrp *group=proc_pgrp(p,&session);
    if(!group)return ENOTTY;
    if(!isctty_sp(p,tp,session)){
        tty_unlock(tp);pgrp_rele(group);tty_lock(tp);return ENOTTY;
    }
    if(!SESS_LEADER(p,session)){
        os_atomic_andnot(&p->p_flag,P_CONTROLT,relaxed);
        tty_unlock(tp);pgrp_rele(group);tty_lock(tp);return 0;
    }
    proc_list_lock();session_lock(session);
    struct pgrp *foreground=tp->t_pgrp;
    struct session *previous=tp->t_session;
    vnode_t vnode=session->s_ttyvp;
    bool vnode_ref=(os_atomic_andnot_orig(&session->s_refcount,S_CTTYREF,relaxed)&S_CTTYREF)!=0;
    struct tty *held=session_clear_tty_locked(session);
    tp->t_pgrp=PGRP_NULL;tp->t_session=SESSION_NULL;
    /* Native enterpgrp updates p_sessionid under this same list lock. Clear
     * every member atomically with the detach, without racing a new session. */
    proc_t member;LIST_FOREACH(member,&allproc,p_list)
        if(member->p_sessionid==session->s_sid)os_atomic_andnot(&member->p_flag,P_CONTROLT,relaxed);
    session_unlock(session);proc_list_unlock();
    tty_unlock(tp);
    /* Membership still identifies the former foreground group. P_CONTROLT
     * was deliberately cleared above, so do not filter recipients by it. */
    if(foreground){pgsignal(foreground,SIGHUP,0);pgsignal(foreground,SIGCONT,0);pgrp_rele(foreground);}
    if(vnode_ref&&vnode)vnode_rele(vnode);
    if(held)ttyfree(held);
    if(previous)session_rele(previous);
    pgrp_rele(group);tty_lock(tp);return 0;
}
