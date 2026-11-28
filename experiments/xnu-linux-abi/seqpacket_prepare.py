"""Record-preserving Unix sockets backed by XNU's local socket queues."""
from elf_prepare import replace_once


def protocol(source):
    anchor = '\t{\n\t\t.pr_ctlinput =  raw_ctlinput,'
    return replace_once(source, anchor, '''\t{
        .pr_type =      SOCK_SEQPACKET,
        .pr_flags =     PR_ATOMIC | PR_CONNREQUIRED | PR_WANTRCVD | PR_RIGHTS | PR_PCBLOCK,
        .pr_ctloutput = uipc_ctloutput,
        .pr_usrreqs =   &uipc_usrreqs,
        .pr_lock =      unp_lock,
        .pr_unlock =    unp_unlock,
        .pr_getlock =   unp_getlock
    },
'''+anchor)


def pcb(source):
    anchor = '\tdecl_lck_mtx_data(, unp_mtx);           /* per unpcb lock */'
    return replace_once(source, anchor, anchor + '''
    uint32_t unp_seqpacket_hiwat;
    uint32_t unp_seqpacket_mbmax;''')


def local(source):
    source = source.replace('case SOCK_STREAM:', 'case SOCK_SEQPACKET:\n\tcase SOCK_STREAM:')
    source = source.replace('so->so_type == SOCK_STREAM && unp->unp_conn != 0',
                            'so->so_type != SOCK_DGRAM && unp->unp_conn != 0')
    source = replace_once(source, 'if (so->so_type == SOCK_STREAM) {',
                          'if (so->so_type != SOCK_DGRAM) {')
    source = replace_once(source, 'if (unp->unp_socket->so_type == SOCK_STREAM && unp->unp_conn)',
                          'if (so->so_type != SOCK_DGRAM && unp->unp_conn)')
    source = replace_once(source, '\t\tcase SOCK_SEQPACKET:\n\tcase SOCK_STREAM:\n\t\t\terror = soreserve',
        '''        case SOCK_SEQPACKET:
            so->so_snd.sb_lowat = 1;
            error = soreserve(so, 212992, 212992);
            break;
        case SOCK_STREAM:
            error = soreserve''')

    anchor = 'static int\nuipc_rcvd('
    source = replace_once(source, anchor, '''/* Both sockets' PCB locks are held when their queue accounting changes.
 * The sender lock also protects the receiver's last published queue charges. */
static void
rd_unp_seqpacket_window(struct unpcb *sender)
{
    struct sockbuf *snd = &sender->unp_socket->so_snd;
    struct unpcb *peer = sender->unp_conn;
    uint32_t used = peer ? peer->unp_cc : 0;
    uint32_t memory = peer ? peer->unp_mbcnt : 0;
    snd->sb_hiwat = sender->unp_seqpacket_hiwat - MIN(used, sender->unp_seqpacket_hiwat);
    snd->sb_mbmax = sender->unp_seqpacket_mbmax - MIN(memory, sender->unp_seqpacket_mbmax);
}

/* Called under the sender's lock immediately after native sbreserve. */
void rd_unp_seqpacket_resize(struct socket *);

void
rd_unp_seqpacket_resize(struct socket *so)
{
    struct unpcb *unp = sotounpcb(so);
    unp->unp_seqpacket_hiwat = so->so_snd.sb_hiwat;
    unp->unp_seqpacket_mbmax = so->so_snd.sb_mbmax;
    rd_unp_seqpacket_window(unp);
}

'''+anchor)
    source = replace_once(source, '\t\t/*\n\t\t * Adjust backpressure on sender',
        '''        if (so->so_type == SOCK_SEQPACKET) {
            unp->unp_mbcnt = rcv->sb_mbcnt;
            unp->unp_cc = rcv->sb_cc;
            rd_unp_seqpacket_window(sotounpcb(so2));
        } else {
        /* Adjust backpressure on sender''')
    source = replace_once(source,
        '\t\tunp->unp_cc = rcv->sb_cc;\n\t\tif (sb_notify(&so2->so_snd))',
        '\t\tunp->unp_cc = rcv->sb_cc;\n        }\n\t\tif (sb_notify(&so2->so_snd))')
    source = replace_once(source, '\t\tif (unp->unp_flags & UNP_TRACE_MDNS) {',
        '\t\tif (so->so_type == SOCK_STREAM && (unp->unp_flags & UNP_TRACE_MDNS)) {')
    anchor = '''\t\tdidreceive = control ?
\t\t    sbappendcontrol(rcv, m, control, &error) : sbappend(rcv, m);

\t\tsnd->sb_mbmax'''
    source = replace_once(source, anchor, '''        if (so->so_type == SOCK_SEQPACKET) {
            /* Atomic receive consumes one record, including an empty record. */
            if (m != NULL) m_last(m)->m_flags |= M_EOR;
            didreceive = control ? sbappendcontrol(rcv, m, control, &error) :
                sbappendrecord(rcv, m);
            if (!didreceive && !control && !error) error = ENOBUFS;
            unp->unp_conn->unp_mbcnt = rcv->sb_mbcnt;
            unp->unp_conn->unp_cc = rcv->sb_cc;
            rd_unp_seqpacket_window(unp);
        } else {
            didreceive = control ?
                sbappendcontrol(rcv, m, control, &error) : sbappend(rcv, m);
\t\tsnd->sb_mbmax''')
    source = replace_once(source, '\t\tunp->unp_conn->unp_cc = rcv->sb_cc;\n\t\tif (didreceive)',
                          '\t\tunp->unp_conn->unp_cc = rcv->sb_cc;\n        }\n\t\tif (didreceive)')
    anchor = '\tunp->unp_socket = so;'
    source = replace_once(source, anchor, anchor + '''
    if (so->so_type == SOCK_SEQPACKET) {
        unp->unp_seqpacket_hiwat = so->so_snd.sb_hiwat;
        unp->unp_seqpacket_mbmax = so->so_snd.sb_mbmax;
    }''')
    return source


def socket_core(source):
    source = replace_once(source,
        '\tif ((atomic && resid > so->so_snd.sb_hiwat) ||\n\t    clen > so->so_snd.sb_hiwat) {',
        '''    uint32_t capacity = so->so_snd.sb_hiwat;
    if (SOCK_DOM(so) == AF_UNIX && so->so_type == SOCK_SEQPACKET) {
        const struct unpcb *unp = sotounpcb(so);
        if (unp) capacity = unp->unp_seqpacket_hiwat;
    }
    if ((atomic && resid > capacity) || clen > capacity) {''')
    source = replace_once(source, 'int\nsosendcheck(',
                          'void rd_unp_seqpacket_resize(struct socket *);\n\nint\nsosendcheck(')
    anchor = '\t\t\t\tsb->sb_idealsize = (u_int32_t)optval;'
    source = replace_once(source, anchor, anchor + '''
                if (sb == &so->so_snd && SOCK_DOM(so) == AF_UNIX &&
                    so->so_type == SOCK_SEQPACKET && sotounpcb(so)) {
                    rd_unp_seqpacket_resize(so);
                }''')
    anchor = '\t\t\t\tif (unp != NULL && unp->unp_conn != NULL) {\n\t\t\t\t\thiwat += unp->unp_conn->unp_cc;'
    source = replace_once(source, anchor, '''                if (unp != NULL && so->so_type == SOCK_SEQPACKET) {
                    hiwat = unp->unp_seqpacket_hiwat;
                } else if (unp != NULL && unp->unp_conn != NULL) {
                    hiwat += unp->unp_conn->unp_cc;''')
    anchor = '\tif (SOCK_DOM(so) == PF_LOCAL) {\n\t\tstruct unpcb *unp = sotounpcb(so);'
    source = replace_once(source, anchor,
        '\tif (SOCK_DOM(so) == PF_LOCAL && so->so_type != SOCK_SEQPACKET) {\n\t\tstruct unpcb *unp = sotounpcb(so);')
    return source
