#ifndef RDXNU_UDP_ERROR_H
#define RDXNU_UDP_ERROR_H

struct socket;
struct sockaddr;
struct mbuf;

/* Native UDP control-input bridge. The PCB's socket is locked by the caller. */
struct rd_udp_error_info {
    int error;
    uint32_t detail;
    uint8_t type;
    uint8_t code;
};

bool rd_linux_udp_error(struct socket *, const struct rd_udp_error_info *,
    const struct sockaddr *, const struct sockaddr *, struct mbuf *, size_t, size_t);
bool rd_linux_socket_error_pending(struct socket *);

#endif
