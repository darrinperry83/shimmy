bool rd_linux_socket_error_pending(struct socket *);
/* Native socket lifecycle filter for Linux epoll. The socket's own knote list
 * supplies wakeups and fd-close teardown. Unlike Darwin EVFILT_SOCK, a closed
 * connection remains level-ready until the subscription is disabled/deleted.
 * No data-read/write subscription is needed for an initial zero event mask. */
static uint32_t rd_sockstate_bits(struct knote *kn,struct socket *so)
{
 uint32_t bits=(so->so_error||rd_linux_socket_error_pending(so))?8U:0;
 if((so->so_state&(SS_CANTRCVMORE|SS_CANTSENDMORE))==(SS_CANTRCVMORE|SS_CANTSENDMORE))bits|=16;
 if(so->so_state&SS_CANTRCVMORE)bits|=kn->kn_sfflags&0x2001U;
 return bits;
}
static int rd_sockstate_ready(struct knote *kn,struct kevent_qos_s *kev,struct socket *so)
{
 uint32_t bits=rd_sockstate_bits(kn,so);kn->kn_fflags=bits;
 if(bits&&kev)knote_fill_kevent(kn,kev,bits);return bits!=0;
}
static int rd_sockstate_event(struct knote *kn,long hint)
{
 struct socket *so=fp_get_data(kn->kn_fp);bool locked=(hint&SO_FILT_HINT_LOCKED)!=0;
 if(!locked)socket_lock(so,1);int ready=rd_sockstate_ready(kn,NULL,so);
 if(!locked)socket_unlock(so,1);return ready;
}
static int rd_sockstate_touch(struct knote *kn,struct kevent_qos_s *kev)
{
 struct socket *so=fp_get_data(kn->kn_fp);socket_lock(so,1);
 kn->kn_sfflags=kev->fflags;int ready=rd_sockstate_ready(kn,NULL,so);socket_unlock(so,1);return ready;
}
static int rd_sockstate_process(struct knote *kn,struct kevent_qos_s *kev)
{
 struct socket *so=fp_get_data(kn->kn_fp);socket_lock(so,1);
 int ready=rd_sockstate_ready(kn,kev,so);socket_unlock(so,1);return ready;
}
SECURITY_READ_ONLY_EARLY(struct filterops) rd_sockstate_filtops={.f_isfd=1,
 .f_detach=filt_sockdetach,.f_event=rd_sockstate_event,.f_touch=rd_sockstate_touch,.f_process=rd_sockstate_process};
int rd_linux_socket_state_kqfilter(struct fileproc *fp,struct knote *kn,struct kevent_qos_s *kev)
{
 if(kn->kn_filter!=EVFILT_SOCK)return soo_kqfilter(fp,kn,kev);
 struct socket *so=fp_get_data(fp);socket_lock(so,1);
 so_update_last_owner_locked(so,PROC_NULL);so_update_policy(so);
 kn->kn_filtid=EVFILTID_RDXNU_SOCKSTATE;kn->kn_sfflags=kev->fflags;
 if(KNOTE_ATTACH(&so->so_klist,kn))so->so_flags|=SOF_KNOTE;
 int ready=rd_sockstate_ready(kn,NULL,so);socket_unlock(so,1);return ready;
}
