"""Native Unix datagram socket ABI and send-time credential attachment."""
from pathlib import Path
from elf_prepare import replace_once
import seqpacket_prepare
import udp_error_prepare
import socket_caps_prepare
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 root=Path(root)
 def read(relative):
  p=root/relative;before,data=edits[p] if p in edits else (p.read_bytes(),p.read_bytes());return p,before,data.decode()
 p,before,s=read('bsd/kern/rdxnu_linux_exec.h')
 s=replace_once(s,'    case ENOTSUP: return 95;', '''    case EDOM: return 33; case ENODATA: return 61;
    case ENOTSOCK: return 88; case EDESTADDRREQ: return 89; case EMSGSIZE: return 90;
    case EPROTOTYPE: return 91; case ENOPROTOOPT: return 92; case EPROTONOSUPPORT: return 93;
    case ESOCKTNOSUPPORT: return 94; case EAFNOSUPPORT: return 97; case EADDRINUSE: return 98;
    case EADDRNOTAVAIL: return 99; case ENETDOWN: return 100; case ENETUNREACH: return 101;
    case ENETRESET: return 102; case ECONNABORTED: return 103; case ECONNRESET: return 104;
    case ENOBUFS: return 105; case EISCONN: return 106; case ENOTCONN: return 107;
    case ESHUTDOWN: return 108; case ETOOMANYREFS: return 109; case ETIMEDOUT: return 110;
    case ECONNREFUSED: return 111; case EHOSTDOWN: return 112; case EHOSTUNREACH: return 113; case EREMOTE: return 66;
    case EALREADY: return 114; case EINPROGRESS: return 115;
    case ENOTSUP: return 95;''')
 s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'sockets/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
 s=replace_once(s,'    else if(nr==136)', '    else if((nr>=198&&nr<=212)||nr==242||nr==269)value=rd_linux_socket_dispatch(p,state,nr);\n    else if(nr==136)')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/kern/uipc_syscalls.c')
 s=replace_once(s,'int\naccept_nocancel(proc_ref_t p, struct accept_nocancel_args *uap,\n    int32_ref_t retval)', 'static int\nrd_accept_native(proc_ref_t p, struct accept_nocancel_args *uap,\n    int32_ref_t retval,bool rd_linux,uint32_t rd_linux_flags)')
 start=s.index('static int\nrd_accept_native(');end=s.index('\nint\naccept(proc_ref_t',start)
 accept=s[start:end]
 accept=replace_once(accept,'\tfp_set_data(fp, so);', '''\tfp_set_data(fp, so);
    if(rd_linux){
        error=rd_sock_adopt(fp,rd_linux_flags);
        if(error){fp_free(p,newfd,fp);socket_lock(so,1);so->so_state&=~SS_NOFDREF;socket_unlock(so,1);soclose(so);sodereference(head);goto out;}
    }''')
 accept=replace_once(accept,'\tif (sa == NULL) {', '''    if(rd_linux){if(uap->name)error=rd_sock_name(sa,uap->name,uap->anamelen);else error=0;if(sa)free_sockaddr(sa);goto releasefd;}
\tif (sa == NULL) {''')
 accept=replace_once(accept,'\tproc_fdlock(p);\n\tprocfdtbl_releasefd(p, newfd, NULL);', '''    if(rd_linux&&error){(void)fp->fp_glob->fg_ops->fo_close(fp->fp_glob,vfs_context_current());fp_free(p,newfd,fp);goto out;}
\tproc_fdlock(p);
\tprocfdtbl_releasefd(p, newfd, NULL);''')
 s=s[:start]+accept+'''
int accept_nocancel(proc_ref_t p,struct accept_nocancel_args *uap,int32_ref_t result)
{return rd_accept_native(p,uap,result,false,0);}
'''+s[end:]
 s=replace_once(s,'static int\nrd_accept_native(', 'static int rd_sock_adopt(struct fileproc *,uint32_t);\nstatic int rd_sock_name(struct sockaddr *,user_addr_t,user_addr_t);\nstatic int\nrd_accept_native(')
 native=(HERE/'sockets/native.inc').read_text().replace('struct rd_sock_iov {',(HERE/'sockets/stream.inc').read_text()+'\nstruct rd_sock_iov {')
 native=replace_once(native,'static int rd_sock_name(', (HERE/'sockets/inet.inc').read_text()+'\nstatic int rd_sock_name(')
 native=replace_once(native,'static int rd_sock_send(', (HERE/'sockets/rights.inc').read_text()+'\nstatic int rd_sock_send(')
 route_dump=(HERE/'sockets/route_dump.inc').read_text()
 route_dump=replace_once(route_dump,'static int\nrd_route_mutate(',
     (HERE/'sockets/ipv4_config.inc').read_text()+'\nstatic int\nrd_route_mutate(')
 native=replace_once(native,'int64_t rd_linux_socket_call(', (HERE/'sockets/uevent.inc').read_text()+'\n'+route_dump+'\n'+(HERE/'sockets/generic.inc').read_text()+'\n'+(HERE/'sockets/packet.inc').read_text()+'\n'+(HERE/'sockets/udp_error.inc').read_text()+'\nint64_t rd_linux_socket_call(')
 edits[p]=(before,(s+'\n'+native).encode())
 for relative, transform in [('bsd/kern/uipc_proto.c',seqpacket_prepare.protocol),
                            ('bsd/sys/unpcb.h',seqpacket_prepare.pcb)]:
  p,before,s=read(relative)
  edits[p]=(before,transform(s).encode())
 p,before,s=read('bsd/kern/uipc_usrreq.c')
 s=replace_once(s,'static int\nuipc_accept(', 'bool rd_linux_socket_domain(struct socket *,uint64_t *);\nstatic struct sockaddr rd_linux_sun_noname={.sa_len=2,.sa_family=AF_UNIX};\nstatic int\nuipc_accept(')
 s=s.replace('*nam = dup_sockaddr(SA(&sun_noname), 1);','uint64_t rd_domain=0;\n\t\t*nam = dup_sockaddr(rd_linux_socket_domain(so,&rd_domain)?&rd_linux_sun_noname:SA(&sun_noname), 1);')
 s=replace_once(s,'\t\t\tfrom = &sun_noname;', '\t\t\tuint64_t rd_domain=0;from=rd_linux_socket_domain(so,&rd_domain)?&rd_linux_sun_noname:&sun_noname;')
 s=replace_once(s,'\tif (unp == 0 || unp->unp_vnode == 0) {', '    uint64_t rd_domain=0;\n\tif (unp == 0 || (unp->unp_vnode == 0 && !(unp->unp_addr && unp->unp_addr->sun_len>2 && !unp->unp_addr->sun_path[0] && rd_linux_socket_domain(so,&rd_domain)))) {')
 s=replace_once(s,'static int\nuipc_send(', 'int rd_linux_socket_listen_cred(struct socket *,proc_t);\nint rd_linux_socket_stream_connect(struct socket *,struct socket *,struct socket *,proc_t);\nvoid rd_linux_socket_pending_detach(struct socket *);\nbool rd_linux_socket_peer_reset(struct socket *,int);\nint rd_linux_socket_metadata(struct socket *,struct socket *,proc_t,struct mbuf **);\nstatic int\nuipc_send(')
 anchor='\t\tif (sbappendaddr(&so2->so_rcv, from, m, control, &error)) {'
 s=replace_once(s,anchor,'''        error=rd_linux_socket_metadata(so2,so,p,&control);
        if(error){if(so!=so2)socket_unlock(so2,1);if(nam)unp_disconnect(unp);break;}
'''+anchor)
 s=replace_once(s,'\t\tdidreceive = control ?', '        error=rd_linux_socket_metadata(so2,so,p,&control);\n        if(error){if(so!=so2)socket_unlock(so2,1);break;}\n\t\tdidreceive = control ?')
 s=replace_once(s,'\tso->so_error = (u_short)errno;', '\tif(!rd_linux_socket_peer_reset(so,errno))so->so_error = (u_short)errno;')
 # Abstract names reuse the native listener reference and connect2 path.
 s=replace_once(s,'static void\nunp_detach(', (HERE/'sockets/abstract.inc').read_text()+'\nstatic void\nunp_detach(')
 s=replace_once(s,'\tint so_locked = 1;', '\tif(unp->unp_addr&&rd_abstract_address(SA(unp->unp_addr)))rd_abstract_detach(unp->unp_socket);\n\tint so_locked = 1;')
 start=s.index('static int\nunp_bind(');end=s.index('static int\nunp_connect(',start)
 bind=s[start:end]
 bind=replace_once(bind,'\t/*\n\t * Check if the socket is already bound to an address\n\t */\n\tif (unp->unp_vnode != NULL) {', '    uint64_t rd_domain=0;bool rd_owned=rd_linux_socket_domain(so,&rd_domain);\n    if(rd_owned&&rd_abstract_address(nam))return rd_abstract_bind(so,nam,rd_domain);\n    if (unp->unp_vnode != NULL || (rd_owned&&unp->unp_addr)) {')
 bind=bind.replace('\tif (unp->unp_vnode != NULL) {','\tif (unp->unp_vnode != NULL || (rd_owned&&unp->unp_addr)) {')
 s=s[:start]+bind+s[end:]
 start=s.index('static int\nunp_connect(');end=s.index('\nint\nunp_connect2(',start)
 connect=s[start:end]
 connect=replace_once(connect,'\tstruct vnode *vp;', '\tstruct vnode *vp = NULL;')
 connect=replace_once(connect,'\tchar *path = UNP_FORGE_PATH(soun, len);', '    if(rd_abstract_address(nam)){\n        uint64_t domain=0;if(!rd_linux_socket_domain(so,&domain))return EAFNOSUPPORT;\n        socket_unlock(so,0);lck_mtx_lock(&unp_connect_lock);\n        struct rd_abstract *entry=rd_abstract_find(domain,so->so_type,nam);\n        if(!entry){lck_mtx_unlock(&unp_connect_lock);socket_lock(so,0);return ECONNREFUSED;}\n        so2=entry->socket;socket_lock(so2,1);lck_mtx_unlock(&unp_connect_lock);\n        goto rd_have_listener;\n    }\n\tchar *path = UNP_FORGE_PATH(soun, len);')
 connect=replace_once(connect,'\tif (so2->so_pcb == NULL) {','rd_have_listener:\n\tif (so2->so_pcb == NULL) {')
 connect=replace_once(connect,'\tvnode_put(vp);','\tif(vp)vnode_put(vp);')
 s=s[:start]+connect+s[end:]
 s=replace_once(s,'static int\nunp_listen(', 'int rd_linux_socket_listen_cred(struct socket *,proc_t);\nint rd_linux_socket_stream_connect(struct socket *,struct socket *,struct socket *,proc_t);\nvoid rd_linux_socket_pending_detach(struct socket *);\nstatic int\nunp_listen(')
 s=replace_once(s,'\tunp->unp_flags |= UNP_HAVEPCCACHED;\n\treturn 0;', '\tunp->unp_flags |= UNP_HAVEPCCACHED;\n\treturn rd_linux_socket_listen_cred(unp->unp_socket,p);')
 s=replace_once(s,'\tint so_locked = 1;', '\trd_linux_socket_pending_detach(unp->unp_socket);\n\tint so_locked = 1;')
 s=replace_once(s,'\t\t/* Hold the reference on listening socket until the end */', '''        error=rd_linux_socket_stream_connect(so,so2,so3,p);
        if(error){
            /* sonewconn owns one reference and queued an attached PCB.
             * sofreelastref alone neither detaches that PCB nor unlocks it.
             * Abort removes the incomplete queue entry; the final unlock
             * releases the creation reference through native unp teardown. */
            socket_unlock(so2,1);socket_lock(so3,0);
            (void)soabort(so3);socket_unlock(so3,1);goto out;
        }
\t\t/* Hold the reference on listening socket until the end */''')
 s=replace_once(s,'int\nunp_externalize(', 'bool rd_linux_socket_recv_cloexec(void);\nint\nunp_externalize(')
 s=replace_once(s,'\t\tfp->fp_glob = rp[i];', '\t\tfp->fp_glob = rp[i];\n\t\tif(rd_linux_socket_recv_cloexec())fp->fp_flags|=FP_CLOEXEC;')
 edits[p]=(before,seqpacket_prepare.local(s).encode())
 p,before,s=read('bsd/kern/uipc_socket.c')
 head = ('int\nsoreceive(struct socket *so, struct sockaddr **psa, struct uio *uio,\n'
         '    struct mbuf **mp0, struct mbuf **controlp, int *flagsp)')
 s=replace_once(s,head,'''int rd_soreceive_record(struct socket *,struct sockaddr **,struct uio *,
    struct mbuf **,struct mbuf **,int *,ssize_t *);

int
soreceive(struct socket *so, struct sockaddr **psa, struct uio *uio,
    struct mbuf **mp0, struct mbuf **controlp, int *flagsp)
{
    return rd_soreceive_record(so,psa,uio,mp0,controlp,flagsp,NULL);
}

int
rd_soreceive_record(struct socket *so, struct sockaddr **psa, struct uio *uio,
    struct mbuf **mp0, struct mbuf **controlp, int *flagsp, ssize_t *record_length)''')
 start=s.index('int\nrd_soreceive_record(')
 tail=s[start:]
 tail=replace_once(tail,'\tmoff = 0;\n\toffset = 0;', '''    /* SB_LOCK pins this record through peeks and delivery to the caller. */
    if (record_length) *record_length = m ? m_length(m) : 0;
\tmoff = 0;
\toffset = 0;''')
 edits[p]=(before,seqpacket_prepare.socket_core(s[:start]+tail).encode())
 p,before,s=read('bsd/kern/kern_descrip.c')
 s=replace_once(s,'\tcase DTYPE_NETPOLICY:\n\t\treturn (fg->fg_lflags & FG_CONFINED) == 0;', '\tcase DTYPE_NETPOLICY:\n\tcase DTYPE_RDXNU_PIDFD:\n\t\treturn (fg->fg_lflags & FG_CONFINED) == 0;')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/kern/kern_event.c')
 s=replace_once(s,'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY)error=ENOTSUP;', 'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_SOCKET)error=ENOTSUP;')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/net/route_private.h')
 anchor='extern void sin_set_ifscope(struct sockaddr *, unsigned int);'
 s=replace_once(s,anchor,(HERE/'sockets/ipv4_route_metadata.h').read_text()+'''extern int rd_route_socket_add_locked(struct sockaddr *, struct sockaddr *,
    struct sockaddr *, int, struct rtentry **, unsigned int);
extern void rd_linux_rtnl_route_locked(struct rtentry *, int);
'''+anchor)
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/net/route.c')
 s=replace_once(s,'''static int rtrequest_common_locked(int, struct sockaddr *,
    struct sockaddr *, struct sockaddr *, int, struct rtentry **,
    unsigned int);''','''static int rtrequest_common_locked(int, struct sockaddr *,
    struct sockaddr *, struct sockaddr *, int, struct rtentry **,
    unsigned int, bool);''')
 s=replace_once(s,'(flags & ~RTF_IFSCOPE), ret_nrt, IFSCOPE_NONE);',
     '(flags & ~RTF_IFSCOPE), ret_nrt, IFSCOPE_NONE, false);')
 s=replace_once(s,'''int
rtrequest_scoped_locked(int req, struct sockaddr *dst,
    struct sockaddr *gateway, struct sockaddr *netmask, int flags,
    struct rtentry **ret_nrt, unsigned int ifscope)''','''static int
rd_rtrequest_scoped_locked(int req, struct sockaddr *dst,
    struct sockaddr *gateway, struct sockaddr *netmask, int flags,
    struct rtentry **ret_nrt, unsigned int ifscope, bool defer_add_notification)''')
 s=replace_once(s,'''\t           flags, ret_nrt, ifscope);
}

/*
 * Do appropriate manipulations''','''\t           flags, ret_nrt, ifscope, defer_add_notification);
}

int
rtrequest_scoped_locked(int req, struct sockaddr *dst,
    struct sockaddr *gateway, struct sockaddr *netmask, int flags,
    struct rtentry **ret_nrt, unsigned int ifscope)
{
    return rd_rtrequest_scoped_locked(req, dst, gateway, netmask, flags, ret_nrt, ifscope, false);
}

/* Defer the notification until PF_ROUTE applies the requested interface. */
int
rd_route_socket_add_locked(struct sockaddr *dst, struct sockaddr *gateway,
    struct sockaddr *netmask, int flags, struct rtentry **ret_nrt, unsigned int ifscope)
{
    return rd_rtrequest_scoped_locked(RTM_ADD, dst, gateway, netmask, flags, ret_nrt, ifscope, true);
}

/*
 * Do appropriate manipulations''')
 s=replace_once(s,'''struct rtentry **ret_nrt, unsigned int ifscope)
{
\tint error = 0;
\trtentry_ref_t rt;''','''struct rtentry **ret_nrt, unsigned int ifscope, bool defer_add_notification)
{
\tint error = 0;
\trtentry_ref_t rt;''')
 s=replace_once(s,'\t\told_rt_refcnt = rt->rt_refcnt;\n\t\trt->rt_flags &= ~RTF_UP;',
     '\t\told_rt_refcnt = rt->rt_refcnt;\n        rd_linux_rtnl_route_locked(rt, RTM_DELETE);\n\t\trt->rt_flags &= ~RTF_UP;')
 s=replace_once(s,'''\t\tif (req == RTM_ADD &&
\t\t    !(rt->rt_flags & RTF_HOST) && rt_mask(rt) != NULL) {''','''        if (req == RTM_ADD && !defer_add_notification)
            rd_linux_rtnl_route_locked(rt, RTM_ADD);
\t\tif (req == RTM_ADD &&
\t\t    !(rt->rt_flags & RTF_HOST) && rt_mask(rt) != NULL) {''')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/net/rtsock.c')
 s=replace_once(s,'error = rtrequest_scoped_locked(RTM_ADD,\n\t\t    info.rti_info[RTAX_DST],',
     'error = rd_route_socket_add_locked(info.rti_info[RTAX_DST],')
 s=replace_once(s,'\t\t\tRT_REMREF_LOCKED(saved_nrt);\n\t\t\tRT_UNLOCK(saved_nrt);',
     '            rd_linux_rtnl_route_locked(saved_nrt, RTM_ADD);\n\t\t\tRT_REMREF_LOCKED(saved_nrt);\n\t\t\tRT_UNLOCK(saved_nrt);')
 s=replace_once(s,'\t\t\troute_event_enqueue_nwk_wq_entry(rt, NULL, ROUTE_ENTRY_REFRESH, NULL, TRUE);',
     '            rd_linux_rtnl_route_locked(rt, RTM_CHANGE);\n\t\t\troute_event_enqueue_nwk_wq_entry(rt, NULL, ROUTE_ENTRY_REFRESH, NULL, TRUE);')
 s=replace_once(s,'SYSCTL_NODE(_net, PF_ROUTE, routetable, CTLFLAG_RD | CTLFLAG_LOCKED,',
     'SYSCTL_NODE(_net, PF_ROUTE, routetable, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN,')
 s=replace_once(s,'void\nrt_ifmsg(struct ifnet *ifp)', '''bool rd_linux_rtnl_watching(void);
void rd_linux_rtnl_link(struct ifnet *,bool);
void rd_linux_rtnl_address(struct ifnet *,bool,const struct sockaddr *,
    const struct sockaddr *,const struct sockaddr *);

void
rt_ifmsg(struct ifnet *ifp)''')
 start=s.index('\nrt_ifmsg(struct ifnet *ifp)')
 end=s.index('\nrt_newmaddrmsg(',start)
 routing=s[start:end]
 routing=replace_once(routing,'\tstruct if_msghdr *ifm;', '''    rd_linux_rtnl_link(ifp,false);
\tstruct if_msghdr *ifm;''')
 routing=replace_once(routing,'\tRT_LOCK_ASSERT_HELD(rt);', '''\tRT_LOCK_ASSERT_HELD(rt);

    if (!error && rd_linux_rtnl_watching() && (cmd == RTM_ADD || cmd == RTM_DELETE)) {
        IFA_LOCK_SPIN(ifa);
        if (ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET6)
            rd_linux_rtnl_address(ifp,cmd==RTM_DELETE,ifa->ifa_addr,ifa->ifa_netmask,ifa->ifa_dstaddr);
        IFA_UNLOCK(ifa);
    }''')
 edits[p]=(before,(s[:start]+routing+s[end:]+'\n'+(HERE/'sockets/native_ipv4_route.inc').read_text()).encode())
 p,before,s=read('bsd/netinet/in.c')
 s=replace_once(s,'static int in_ifinit(','''bool rd_linux_rtnl_watching(void);
void rd_linux_rtnl_address(struct ifnet *, bool, const struct sockaddr *,
    const struct sockaddr *, const struct sockaddr *);

/* An address can succeed with no new route, for example on a shared subnet. */
static void
rd_linux_in_addr_changed(struct ifnet *ifp, struct ifaddr *ifa, bool removed)
{
    IFA_LOCK_ASSERT_HELD(ifa);
    if (rd_linux_rtnl_watching()) {
        rd_linux_rtnl_address(ifp, removed, ifa->ifa_addr, ifa->ifa_netmask,
            ifa->ifa_dstaddr);
    }
}

static int in_ifinit(''')
 s=replace_once(s,'''\t\terror = in_ifinit(ifp, ia, &addr, 1);
\t\tif (error == 0) {
\t\t\t(void) ifnet_notify_address(ifp, AF_INET);''','''\t\terror = in_ifinit(ifp, ia, &addr, 1);
\t\tif (error == 0) {
            IFA_LOCK(&ia->ia_ifa);
            rd_linux_in_addr_changed(ifp, &ia->ia_ifa, false);
            IFA_UNLOCK(&ia->ia_ifa);
\t\t\t(void) ifnet_notify_address(ifp, AF_INET);''')
 s=replace_once(s,'''\t\tif ((error == 0) || (error == EEXIST)) {
\t\t\tev_msg.vendor_code''','''        if (error == 0) {
            rd_linux_in_addr_changed(ifp, &ia->ia_ifa, false);
        }
\t\tif ((error == 0) || (error == EEXIST)) {
\t\t\tev_msg.vendor_code''')
 s=replace_once(s,'''\t\tif_detach_ifa(ifp, ifa);
\t\t/* Our reference to this address is dropped at the bottom */''','''\t\tif_detach_ifa(ifp, ifa);
        rd_linux_in_addr_changed(ifp, ifa, true);
\t\t/* Our reference to this address is dropped at the bottom */''')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/net/dlil.c')
 s=replace_once(s,'__private_extern__ int\ndlil_post_msg(', '''void rd_linux_rtnl_link(struct ifnet *,bool);
__private_extern__ int
dlil_post_msg(''')
 s=replace_once(s,'dlil_event_internal(struct ifnet *ifp, struct kev_msg *event, bool update_generation)\n{', '''dlil_event_internal(struct ifnet *ifp, struct kev_msg *event, bool update_generation)
{
    if (event->vendor_code==KEV_VENDOR_APPLE && event->kev_class==KEV_NETWORK_CLASS &&
        event->kev_subclass==KEV_DL_SUBCLASS &&
        (event->event_code==KEV_DL_IF_ATTACHED || event->event_code==KEV_DL_IF_DETACHING ||
        event->event_code==KEV_DL_LINK_ON || event->event_code==KEV_DL_LINK_OFF)) {
        rd_linux_rtnl_link(ifp,event->event_code==KEV_DL_IF_DETACHING);
    }
''')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/net/dlil_input.c')
 s=replace_once(s,'static void\ndlil_input_packet_list_common(','''extern uint32_t rd_linux_packet_count;
void rd_linux_packet_input(ifnet_t, uint64_t, struct mbuf *, const char *);

static void
dlil_input_packet_list_common(''')
 s=replace_once(s,'\t\t/* find which protocol family this packet is for */','''        if (__improbable(os_atomic_load(&rd_linux_packet_count, relaxed)) && frame_header &&
            ifp->if_hdrlen == ETHER_HDR_LEN) {
            rd_linux_packet_input(ifp, ifp->if_creation_generation_id, m, frame_header);
        }

\t\t/* find which protocol family this packet is for */''')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/net/if.c')
 s=replace_once(s,'''__private_extern__ void
if_updown(struct ifnet *ifp, int up)''','''void rd_linux_if_down_routes(struct ifnet *);

__private_extern__ void
if_updown(struct ifnet *ifp, int up)''')
 s=replace_once(s,'''\t\trt_ifmsg(ifp);

\t\tifnet_lock_exclusive(ifp);''','''        /* Publish native route removal before the administrative link event. */
        if (!up) {
            rd_linux_if_down_routes(ifp);
        }
\t\trt_ifmsg(ifp);

\t\tifnet_lock_exclusive(ifp);''')
 anchor='/*\n * Interface ioctls.'
 s=replace_once(s,anchor,'''/*
 * Keep the driver notification and Darwin link-change notification in the
 * native flag-change path. The Linux caller has already authorized the ifnet.
 */
static void
rd_if_set_flags(struct ifnet *ifp, int family, struct ifreq *ifr, uint16_t mask)
{
    (void)ifnet_set_flags(ifp, ifr->ifr_flags, mask);
    if (mask == IFF_UP) {
        ifr->ifr_flags = ifnet_flags(ifp);
    }
    (void)ifnet_ioctl(ifp, family, SIOCSIFFLAGS, (caddr_t)ifr);
    dlil_post_sifflags_msg(ifp);
    ifnet_touch_lastchange(ifp);
}

int rd_linux_if_generation(struct ifnet *, const char *, uint64_t *);
int rd_linux_if_set_up(struct ifnet *, uint64_t, uint32_t, bool);
int rd_linux_if_packet_output(struct ifnet *, uint64_t, struct mbuf *);
int rd_linux_if_packet_membership(struct ifnet *, uint64_t, const struct sockaddr *, ifmultiaddr_t *);

int
rd_linux_if_packet_membership(struct ifnet *ifp, uint64_t generation,
    const struct sockaddr *address, ifmultiaddr_t *membership)
{
    if (!ifnet_get_ioref(ifp)) {
        return ENODEV;
    }
    int error = generation == ifp->if_creation_generation_id ?
        ifnet_add_multicast(ifp, address, membership) : ENODEV;
    ifnet_decr_iorefcnt(ifp);
    return error;
}

int
rd_linux_if_packet_output(struct ifnet *ifp, uint64_t generation, struct mbuf *packet)
{
    if (!ifnet_get_ioref(ifp)) {
        m_freem(packet);
        return ENODEV;
    }
    int error;
    if (ifp->if_creation_generation_id != generation) {
        m_freem(packet);
        error = ENODEV;
    } else {
        error = ifnet_output_raw(ifp, PF_UNSPEC, packet);
    }
    ifnet_decr_iorefcnt(ifp);
    return error;
}

int
rd_linux_if_generation(struct ifnet *ifp, const char *name, uint64_t *generation)
{
    if (!ifnet_get_ioref(ifp)) {
        return ENODEV;
    }
    int error = strcmp(name, ifp->if_xname) ? ENODEV : 0;
    if (!error) {
        *generation = ifp->if_creation_generation_id;
    }
    ifnet_decr_iorefcnt(ifp);
    return error;
}

int
rd_linux_if_set_up(struct ifnet *ifp, uint64_t generation, uint32_t index, bool up)
{
    if (!ifnet_get_ioref(ifp)) {
        return ENODEV;
    }
    int error = 0;
    if (generation != ifp->if_creation_generation_id) {
        error = ENODEV;
    } else if (index != ifnet_index(ifp)) {
        error = EPERM;
    } else if (((ifnet_flags(ifp) & IFF_UP) != 0) != up) {
        struct ifreq ifr = {};
        strlcpy(ifr.ifr_name, ifp->if_xname, sizeof(ifr.ifr_name));
        ifr.ifr_flags = up ? IFF_UP : 0;
        rd_if_set_flags(ifp, AF_INET, &ifr, IFF_UP);
    }
    ifnet_decr_iorefcnt(ifp);
    return error;
}

'''+anchor)
 start=s.index('\t\t(void) ifnet_set_flags(ifp, ifr->ifr_flags,\n')
 end=s.index('\n\t\tbreak;',start)
 s=s[:start]+'''\t\trd_if_set_flags(ifp, SOCK_DOM(so), ifr, (uint16_t)~IFF_CANTCHANGE);'''+s[end:]
 edits[p]=(before,(s+'\n'+(HERE/'sockets/native_ipv4_address.inc').read_text()).encode())
 p,before,s=read('bsd/net/if_bridge.c')
 s=replace_once(s,'static inline bool\nget_and_clear_promisc(','''uint32_t rd_linux_bridge_master(ifnet_t);

/* Snapshot the bridge membership under the same locks as detach. */
uint32_t
rd_linux_bridge_master(ifnet_t interface)
{
    uint32_t index = 0;
    struct bridge_softc *sc;

    lck_mtx_lock(&bridge_list_mtx);
    LIST_FOREACH(sc, &bridge_list, sc_list) {
        BRIDGE_LOCK(sc);
        if (bridge_lookup_member_if(sc, interface) != NULL) {
            index = sc->sc_ifp->if_index;
        }
        BRIDGE_UNLOCK(sc);
        if (index != 0) {
            break;
        }
    }
    lck_mtx_unlock(&bridge_list_mtx);
    return index;
}

static inline bool
get_and_clear_promisc(''')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/netinet/in_pcb.h')
 anchor='\tuint64_t inp_max_pacing_rate; /* Per-connection maximumg pacing rate to be enforced (Bytes/second) */'
 s=replace_once(s,anchor,anchor+'''
    uint64_t inp_rdxnu_route_generation;
    unsigned int inp_rdxnu_route_ifindex;''')
 anchor='extern void in_pcbdispose(struct inpcb *);'
 s=replace_once(s,anchor,anchor+'''
int rd_inp_ipv4_scope(const struct inpcb *, struct in_addr, unsigned int *);''')
 anchor='#define INP2_CONNECTION_IDLE            0x00800000 /* Connection is idle */'
 edits[p]=(before,replace_once(s,anchor,anchor+'''
#define INP2_RDXNU_BIND_IF              0x01000000 /* Linux ingress interface binding */
#define INP2_RDXNU_FREEBIND             0x02000000 /* Linux IPv4 bind before address assignment */''').encode())
 p,before,s=read('bsd/netinet/in_pcb.c')
 s=replace_once(s,'int\nin_pcbbind(struct inpcb *inp,',
     'bool rd_linux_udp_reuseaddr(struct socket *,struct socket *,bool);\nint\nin_pcbbind(struct inpcb *inp,')
 start=s.index('\nin_pcbbind(struct inpcb *inp,')
 end=s.index('\n}',start)+2
 binding=s[start:end]
 binding=replace_once(binding,'''\tASSERT((inp->inp_flags2 & INP2_BIND_IN_PROGRESS) != 0);

\tif (TAILQ_EMPTY(&in_ifaddrhead))''','''\tASSERT((inp->inp_flags2 & INP2_BIND_IN_PROGRESS) != 0);
    /* Snapshot the Linux option before the native bind drops the socket lock. */
    bool freebind=(inp->inp_flags2 & INP2_RDXNU_FREEBIND)!=0;

\tif (!freebind && TAILQ_EMPTY(&in_ifaddrhead))''')
 binding=replace_once(binding,'''\t\t\tifa = ifa_ifwithaddr(SA(&sin));
\t\t\tif (ifa == NULL) {''','''\t\t\tifa = ifa_ifwithaddr(SA(&sin));
\t\t\tif (ifa == NULL && !freebind) {''')
 binding=replace_once(binding,'''\t\t\t} else {
\t\t\t\t/*
\t\t\t\t * Opportunistically determine the outbound''','''\t\t\t} else if (ifa != NULL) {
\t\t\t\t/*
\t\t\t\t * Opportunistically determine the outbound''')
 binding=replace_once(binding,'\tint reuseport = (so->so_options & SO_REUSEPORT);',
     '\tint reuseport = (so->so_options & SO_REUSEPORT);\n'
     '\tbool reuseaddr = (so->so_options & SO_REUSEADDR) != 0;')
 binding=replace_once(binding,'''\t\t\t\t    INPLOOKUP_WILDCARD)) != NULL &&
\t\t\t    (SIN(nam)->sin_addr.s_addr != INADDR_ANY ||''','''\t\t\t\t    INPLOOKUP_WILDCARD)) != NULL &&
\t\t\t    !(reuseaddr && rd_linux_udp_reuseaddr(so, t->inp_socket,
\t\t\t    SIN(nam)->sin_addr.s_addr == INADDR_ANY && t->inp_laddr.s_addr == INADDR_ANY)) &&
\t\t\t    (SIN(nam)->sin_addr.s_addr != INADDR_ANY ||''')
 binding=replace_once(binding,'''\t\t\t    (reuseport & t->inp_socket->so_options) == 0 &&''','''\t\t\t    (reuseport & t->inp_socket->so_options) == 0 &&
\t\t\t    !(reuseaddr && rd_linux_udp_reuseaddr(so, t->inp_socket,
\t\t\t    SIN(nam)->sin_addr.s_addr == INADDR_ANY && t->inp_laddr.s_addr == INADDR_ANY)) &&''')
 s=s[:start]+binding+s[end:]
 anchor='\nint\nin_pcbladdr(struct inpcb *inp,'
 s=replace_once(s,anchor,'''
/* Apply the domain's default only when the caller has no explicit scope.
 * Interface indices are recyclable. Refuse stale assignments instead of
 * falling back to the host's default route. Localhost uses native loopback. */
int
rd_inp_ipv4_scope(const struct inpcb *inp, struct in_addr dst, unsigned int *scope)
{
    if (*scope != IFSCOPE_NONE || !inp->inp_rdxnu_route_generation ||
        IN_LOOPBACK(ntohl(dst.s_addr))) {
        return 0;
    }
    unsigned int index = inp->inp_rdxnu_route_ifindex;
    ifnet_head_lock_shared();
    struct ifnet *ifp = index && index <= (unsigned int)if_index ? ifindex2ifnet[index] : NULL;
    bool valid = ifp && ifp->if_creation_generation_id == inp->inp_rdxnu_route_generation;
    ifnet_head_done();
    if (!valid) {
        return ENETUNREACH;
    }
    *scope = index;
    return 0;
}
'''+anchor)
 anchor='\t\tifscope = inp->inp_boundifp->if_index;\n\t}\n'
 s=replace_once(s,anchor,anchor+'''
    if ((error = rd_inp_ipv4_scope(inp, SIN(nam)->sin_addr, &ifscope)) != 0) {
        return error;
    }
''')
 anchor='\t    SIN(&ro->ro_dst)->sin_addr.s_addr != SIN(nam)->sin_addr.s_addr ||'
 s=replace_once(s,anchor,anchor+'''
        (inp->inp_rdxnu_route_generation && ifscope != IFSCOPE_NONE &&
        ro->ro_rt->rt_ifp && ro->ro_rt->rt_ifp->if_index != ifscope &&
        !IFNET_IS_LOOPBACK(ro->ro_rt->rt_ifp)) ||''')
 # A retained native route can still point to the old address after a
 # DHCP address replacement. Use a live address on that route's interface.
 start=s.index('\nin_pcbladdr(struct inpcb *inp,')
 end=s.index('\n}',start)+2
 source=s[start:end]
 source=replace_once(source,'''\t\t\tia = ifatoia(ro->ro_rt->rt_ifa);
\t\t\tifa_addref(&ia->ia_ifa);''','''\t\t\tia = ifatoia(ro->ro_rt->rt_ifa);
            struct ifnet *source_if = NULL;
            if (ia != NULL && rd_ipv4_source_attached(ia)) {
                ifa_addref(&ia->ia_ifa);
            } else {
                ia = NULL;
                source_if = ro->ro_rt->rt_ifp;
                ifnet_reference(source_if);
            }''')
 source=replace_once(source,'''\t\t\tRT_UNLOCK(ro->ro_rt);
\t\t\terror = 0;''','''\t\t\tRT_UNLOCK(ro->ro_rt);
            /* Interface address lookup takes locks that cannot be acquired
             * while holding the route entry lock. */
            if (source_if != NULL) {
                ia = ifatoia(ifaof_ifpforaddr(SA(&sin), source_if));
                ifnet_release(source_if);
                if (ia != NULL && !rd_ipv4_source_attached(ia)) {
                    ifa_remref(&ia->ia_ifa);
                    ia = NULL;
                }
            }
            error = ia == NULL ? EADDRNOTAVAIL : 0;''')
 s=s[:start]+source+s[end:]
 s=replace_once(s,'int\nin_pcbladdr(struct inpcb *inp,','''static bool
rd_ipv4_source_attached(struct in_ifaddr *ia)
{
    struct ifaddr *ifa = &ia->ia_ifa;
    IFA_LOCK_SPIN(ifa);
    bool attached = (ifa->ifa_debug & (IFD_ATTACHED | IFD_DETACHING | IFD_NOTREADY)) ==
        IFD_ATTACHED && ia->ia_addr.sin_addr.s_addr != INADDR_ANY;
    IFA_UNLOCK(ifa);
    return attached;
}

int
in_pcbladdr(struct inpcb *inp,''')
 anchor='_inp_restricted_recv(struct inpcb *inp, struct ifnet *ifp)\n{\n\tVERIFY(inp != NULL);'
 edits[p]=(before,replace_once(s,anchor,anchor+"""\n
    if (ifp && (inp->inp_flags2 & INP2_RDXNU_BIND_IF) && inp->inp_boundifp != ifp) {
        return TRUE;
    }""").encode())
 p,before,s=read('bsd/netinet6/in6_pcb.c')
 s=replace_once(s,'int\nin6_pcbbind(struct inpcb *inp,',
     'bool rd_linux_udp_reuseaddr(struct socket *,struct socket *,bool);\nint\nin6_pcbbind(struct inpcb *inp,')
 start=s.index('\nin6_pcbbind(struct inpcb *inp,')
 end=s.index('\n}',start)+2
 binding=s[start:end]
 binding=replace_once(binding,'\tint wild = 0, reuseport = (so->so_options & SO_REUSEPORT);',
     '\tint wild = 0, reuseport = (so->so_options & SO_REUSEPORT);\n'
     '\tbool reuseaddr = (so->so_options & SO_REUSEADDR) != 0;')
 v6_share='''!(reuseaddr && rd_linux_udp_reuseaddr(so, t->inp_socket,
                    IN6_IS_ADDR_UNSPECIFIED(&sin6.sin6_addr) &&
                    IN6_IS_ADDR_UNSPECIFIED(&t->in6p_laddr))) &&'''
 binding=replace_once(binding,'\t\t\t\tif (t != NULL &&\n\t\t\t\t    (!IN6_IS_ADDR_UNSPECIFIED',
     '\t\t\t\tif (t != NULL &&\n\t\t\t\t    '+v6_share+'\n\t\t\t\t    (!IN6_IS_ADDR_UNSPECIFIED')
 binding=replace_once(binding,'\t\t\t    (reuseport & t->inp_socket->so_options) == 0 &&',
     '\t\t\t    (reuseport & t->inp_socket->so_options) == 0 &&\n\t\t\t    '+v6_share)
 v4_share='!(reuseaddr && rd_linux_udp_reuseaddr(so, t->inp_socket, t->inp_laddr.s_addr == INADDR_ANY)) &&'
 binding=replace_once(binding,'\t\t\t\t\tif (t != NULL &&\n\t\t\t\t\t    !(t->inp_socket->so_options & SO_REUSEPORT)',
     '\t\t\t\t\tif (t != NULL &&\n\t\t\t\t\t    '+v4_share+'\n\t\t\t\t\t    !(t->inp_socket->so_options & SO_REUSEPORT)')
 binding=replace_once(binding,'t->inp_socket->so_options) == 0 &&\n\t\t\t\t    (t->inp_laddr.s_addr',
     't->inp_socket->so_options) == 0 &&\n\t\t\t\t    '+v4_share+'\n\t\t\t\t    (t->inp_laddr.s_addr')
 edits[p]=(before,(s[:start]+binding+s[end:]).encode())
 p,before,s=read('bsd/netinet/tcp_input.c')
 anchor="\t/* Get listener's no-cellular information, if any */"
 s=replace_once(s,anchor,"    bool head_linux_bound=(oinp->inp_flags2 & INP2_RDXNU_BIND_IF)!=0;\n"+anchor)
 anchor='\t\tinp->inp_boundifp = head_ifscope;'
 edits[p]=(before,replace_once(s,anchor,anchor+"""\n
        if (head_linux_bound) inp->inp_flags2 |= INP2_RDXNU_BIND_IF;""").encode())
 p,before,s=read('bsd/netinet/udp_usrreq.c')
 anchor='\t\tif (outif != NULL) {\n\t\t\tpktinfo++;'
 s=replace_once(s,anchor,"""        if (outif && (inp->inp_flags2 & INP2_RDXNU_BIND_IF) && inp->inp_boundifp != outif) {
            error = EINVAL;
            goto release;
        }
"""+anchor)
 anchor='\tif (addr) {\n\t\tif (inp->inp_faddr.s_addr != INADDR_ANY) {'
 s=replace_once(s,anchor,'''    struct in_addr destination = addr ? SIN(addr)->sin_addr : faddr;
    error = rd_inp_ipv4_scope(inp, destination, &ipoa.ipoa_boundif);
    if (error) {
        goto release;
    }

'''+anchor)
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/netinet/tcp_output.c')
 anchor='\t} else if (!in6_embedded_scope && isipv6 && (IN6_IS_SCOPE_EMBED(&inp->in6p_faddr))) {'
 s=replace_once(s,anchor,'''    } else if (!isipv6) {
        error = rd_inp_ipv4_scope(inp, inp->inp_faddr, &ipoa.ipoa_boundif);
        if (error) {
            m_drop_list(pkt, NULL, DROPTAP_FLAG_DIR_OUT | DROPTAP_FLAG_L2_MISSING,
                DROP_REASON_TCP_PKT_UNSENT, NULL, 0);
            return error;
        }
        if (ipoa.ipoa_boundif != IFSCOPE_NONE) {
            ipoa.ipoa_flags |= IPOAF_BOUND_IF;
        }
'''+anchor)
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/netinet6/udp6_output.c')
 anchor='\t\toptp = in6p->in6p_outputopts;\n\t}'
 s=replace_once(s,anchor,anchor+"""\n
    if ((in6p->inp_flags2 & INP2_RDXNU_BIND_IF) && optp && optp->ip6po_pktinfo &&
        optp->ip6po_pktinfo->ipi6_ifindex && optp->ip6po_pktinfo->ipi6_ifindex != ip6oa.ip6oa_boundif) {
        error = EINVAL;
        goto release;
    }""")
 edits[p]=(before,s.encode())
 return socket_caps_prepare.overlay(root,udp_error_prepare.overlay(root,edits))
