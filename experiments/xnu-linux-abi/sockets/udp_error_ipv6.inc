static bool
rd_udp6_error(struct socket *so, struct mbuf *m, const struct icmp6_hdr *icmp,
    const struct sockaddr *address, int offset, int native_error)
{
	if (offset < 0 || (size_t)m->m_pkthdr.len < (size_t)offset + sizeof(struct udphdr)) {
		return false;
	}
	struct udphdr uh;
	m_copydata(m, offset, sizeof(uh), (caddr_t)&uh);
	size_t payload_offset = (size_t)offset + sizeof(uh);
	size_t udp_length = ntohs(uh.uh_ulen);
	size_t payload_length = udp_length > sizeof(uh) ?
	    MIN(udp_length - sizeof(uh), m->m_pkthdr.len - payload_offset) : 0;
	struct sockaddr_in6 destination = *SIN6(address);
	destination.sin6_port = uh.uh_dport;
	if (sa6_recoverscope(&destination, FALSE)) {
		return false;
	}
	struct sockaddr_in6 offender;
	init_sin6(&offender, m);
	struct rd_udp_error_info info = {
		.error = native_error,
		.type = icmp->icmp6_type,
		.code = icmp->icmp6_code,
	};
	if (icmp->icmp6_type == ICMP6_PACKET_TOO_BIG) {
		info.detail = ntohl(icmp->icmp6_mtu);
	} else if (icmp->icmp6_type == ICMP6_DST_UNREACH) {
		if (icmp->icmp6_code == ICMP6_DST_UNREACH_NOROUTE) {
			info.error = ENETUNREACH;
		} else if (icmp->icmp6_code == ICMP6_DST_UNREACH_ADMIN) {
			info.error = EACCES;
		}
	}
	return rd_linux_udp_error(so, &info, SA(&destination), SA(&offender),
	           m, payload_offset, payload_length);
}
