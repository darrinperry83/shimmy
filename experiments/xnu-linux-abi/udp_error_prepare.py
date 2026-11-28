"""Route validated native UDP control notifications to Linux error queues."""
from pathlib import Path

from elf_prepare import replace_once

HERE = Path(__file__).resolve().parent / "sockets"


def ipv4(source):
    anchor = "void\nudp_ctlinput("
    source = replace_once(source, anchor, (HERE / "udp_error_ipv4.inc").read_text() + "\n" + anchor)
    anchor = "\t\tif (inp != NULL && inp->inp_socket != NULL) {\n\t\t\tudp_lock"
    source = replace_once(source, anchor, """\t\tif (!inp && icp != NULL) {
			struct inpcb *wild = in_pcblookup_hash(&udbinfo, faddr, uh.uh_dport,
			    ip->ip_src, uh.uh_sport, 1, NULL);
			if (wild && wild->inp_socket) {
				struct socket *so = wild->inp_socket;
				udp_lock(so, 1, 0);
				if (in_pcb_checkstate(wild, WNT_RELEASE, 1) != WNT_STOPUSING &&
				    wild->inp_fport == 0) {
					(void)rd_udp4_error(so, m, ip, icp, &uh, off + sizeof(uh),
					    inetctlerrmap[cmd]);
				}
				udp_unlock(so, 1, 0);
			}
		}

""" + anchor)
    return replace_once(source, "\t\t\t} else {\n\t\t\t\t(*notify)(inp, inetctlerrmap[cmd]);", """\t\t\t} else if (!icp || !rd_udp4_error(inp->inp_socket, m, ip, icp, &uh,
			    off + sizeof(uh), inetctlerrmap[cmd])) {
				(*notify)(inp, inetctlerrmap[cmd]);""")


def ipv6(source):
    anchor = "void\nudp6_ctlinput("
    source = replace_once(source, anchor, (HERE / "udp_error_ipv6.inc").read_text() + "\n" + anchor)
    start = source.index("\t\tif (cmd == PRC_MSGSIZE && in6p != NULL", source.index(anchor))
    end = source.index("#if SKYWALK", start)
    return source[:start] + """\t\tbool wildcard = in6p == NULL;
		if (wildcard && icmp6 != NULL) {
			in6p = in6_pcblookup_hash(&udbinfo, &ip6->ip6_dst, uh.uh_dport,
			    ip6_input_getdstifscope(m), &ip6->ip6_src, uh.uh_sport,
			    ip6_input_getsrcifscope(m), 1, NULL);
		}
		bool handled = false, necp = false;
		uuid_t client_uuid;
		if (in6p && in6p->in6p_socket) {
			struct socket *so = in6p->in6p_socket;
			udp_lock(so, 1, 0);
			if (in_pcb_checkstate(in6p, WNT_RELEASE, 1) != WNT_STOPUSING) {
				necp = !wildcard && cmd == PRC_MSGSIZE && icmp6 != NULL &&
				    !uuid_is_null(in6p->necp_client_uuid);
				if (necp) {
					uuid_copy(client_uuid, in6p->necp_client_uuid);
				} else if (icmp6 != NULL && (!wildcard || in6p->inp_fport == 0)) {
					handled = rd_udp6_error(so, m, icmp6, sa, off, inet6ctlerrmap[cmd]);
				}
			}
			udp_unlock(so, 1, 0);
		}
		if (necp) {
			uuid_t null_uuid;
			uuid_clear(null_uuid);
			necp_update_flow_protoctl_event(null_uuid, client_uuid,
			    PRC_MSGSIZE, ntohl(icmp6->icmp6_mtu), 0);
		}
		in6_pcbnotify(&udbinfo, sa, uh.uh_dport,
		    SA(ip6cp->ip6c_src), uh.uh_sport, cmd, cmdarg,
		    (necp || (handled && !wildcard)) ? NULL : notify);
""" + source[end:]


def overlay(root, edits):
    edits[root / "bsd/kern/rdxnu_udp_error.h"] = (None, (HERE / "udp_error.h").read_bytes())
    for name, transform in (("netinet/udp_usrreq.c", ipv4), ("netinet6/udp6_usrreq.c", ipv6)):
        path = root / "bsd" / name
        before, data = edits[path] if path in edits else (path.read_bytes(), path.read_bytes())
        anchor = "#include <netinet/udp_var.h>"
        source = replace_once(data.decode(), anchor, anchor + "\n#include <kern/rdxnu_udp_error.h>")
        edits[path] = (before, transform(source).encode())
    return edits
