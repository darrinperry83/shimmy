static bool
rd_udp4_error(struct socket *so, struct mbuf *m, struct ip *ip,
    const struct icmp *icmp, const struct udphdr *uh, size_t offset,
    int native_error)
{
	if ((size_t)m->m_pkthdr.len < offset) {
		return false;
	}
	struct rd_udp_error_info info = {
		.error = native_error,
		.type = icmp->icmp_type,
		.code = icmp->icmp_code,
	};
	if (icmp->icmp_type == ICMP_UNREACH) {
		switch (icmp->icmp_code) {
		case ICMP_UNREACH_PROTOCOL:
			info.error = ENOPROTOOPT;
			break;
		case ICMP_UNREACH_NEEDFRAG:
			info.detail = ntohs(icmp->icmp_nextmtu);
			break;
		case ICMP_UNREACH_FILTER_PROHIB:
			info.error = EHOSTUNREACH;
			break;
		}
	}
	struct sockaddr_in destination = {
		.sin_len = sizeof(destination),
		.sin_family = AF_INET,
		.sin_port = uh->uh_dport,
		.sin_addr = ip->ip_dst,
	};
	struct sockaddr_in offender = {
		.sin_len = sizeof(offender),
		.sin_family = AF_INET,
		.sin_addr = mtod(m, struct ip *)->ip_src,
	};
	size_t udp_length = ntohs(uh->uh_ulen);
	size_t payload_length = udp_length > sizeof(*uh) ?
	    MIN(udp_length - sizeof(*uh), m->m_pkthdr.len - offset) : 0;
	return rd_linux_udp_error(so, &info, SA(&destination), SA(&offender),
	           m, offset, payload_length);
}
