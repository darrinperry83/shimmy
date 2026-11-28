/* Translate Linux arm64 IPv4/IPv6 socket addresses at the entry boundary.
 * Payload data stays on the native TCP/UDP socket and sockbuf paths. */
enum { RD_AF_UNIX = 1, RD_AF_INET = 2, RD_AF_INET6 = 10 };

static int
rd_sock_native_family(int family)
{
    switch (family) {
    case RD_AF_UNIX: return AF_UNIX;
    case RD_AF_INET: return AF_INET;
    case RD_AF_INET6: return AF_INET6;
    default: return AF_UNSPEC;
    }
}

static int
rd_sock_linux_family(int family)
{
    switch (family) {
    case AF_UNIX: return RD_AF_UNIX;
    case AF_INET: return RD_AF_INET;
    case AF_INET6: return RD_AF_INET6;
    default: return 0;
    }
}

static int
rd_sock_decode_address(struct socket *so, user_addr_t address, uint64_t length,
    struct sockaddr_storage *out)
{
    int family = SOCK_DOM(so);
    if (family == AF_UNIX) {
        return rd_sock_address(address, length, (struct rd_sock_address *)out);
    }
    size_t size = family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    if (length < size || length > sizeof(*out)) return EINVAL;
    if (copyin(address, out, size)) return EFAULT;
    uint16_t linux_family;
    memcpy(&linux_family, out, sizeof(linux_family));
    if (linux_family != rd_sock_linux_family(family)) return EAFNOSUPPORT;
    struct sockaddr *sa = (struct sockaddr *)out;
    sa->sa_len = (uint8_t)size;
    sa->sa_family = (sa_family_t)family;
    return 0;
}

static int
rd_sock_encode_inet_address(const struct sockaddr *sa, unsigned char *bytes, uint32_t *length)
{
    size_t size = sa->sa_family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    if (sa->sa_len != size) return EIO;
    memcpy(bytes, sa, size);
    if (sa->sa_family == AF_INET) {
        memset(bytes + offsetof(struct sockaddr_in, sin_zero), 0, sizeof(((struct sockaddr_in *)0)->sin_zero));
    }
    uint16_t linux_family = (uint16_t)rd_sock_linux_family(sa->sa_family);
    memcpy(bytes, &linux_family, sizeof(linux_family));
    *length = (uint32_t)size;
    return 0;
}
