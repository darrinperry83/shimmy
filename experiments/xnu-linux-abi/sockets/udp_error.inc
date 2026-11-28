#include "rdxnu_udp_error.h"

enum {
    RD_IP_RECVERR = 11,
    RD_IPV6_RECVERR = 25,
    RD_MSG_ERRQUEUE = 0x2000,
    RD_UDP_ERROR_LIMIT = 32,
};

/* Allocations on the ICMP input path are nonblocking. A queued record owns
 * its native mbufs and stays visible even if SO_ERROR has been consumed. */
struct rd_udp_error {
    struct rd_udp_error *next;
    struct mbuf *payload;
    struct sockaddr_storage destination;
    struct sockaddr_storage offender;
    struct rd_udp_error_info info;
    size_t length;
};

static void
rd_udp_error_free(struct rd_udp_error *record)
{
    if (record->payload) m_freem(record->payload);
    kfree_type(struct rd_udp_error, record);
}

static void
rd_udp_error_dispose(struct rd_udp_error *record)
{
    while (record) {
        struct rd_udp_error *next = record->next;
        rd_udp_error_free(record);
        record = next;
    }
}

static struct rd_sock *
rd_udp_error_socket(struct socket *so)
{
    socket_lock_assert_owned(so);
    lck_spin_lock(&rd_sock_lock);
    struct rd_sock *owner = rd_sock_find_locked(so);
    lck_spin_unlock(&rd_sock_lock);
    return owner;
}

bool
rd_linux_socket_error_pending(struct socket *so)
{
    if (so->so_type != SOCK_DGRAM || SOCK_DOM(so) == AF_UNIX) return false;
    struct rd_sock *owner = rd_udp_error_socket(so);
    return owner && owner->error_first;
}

bool
rd_linux_udp_error(struct socket *so, const struct rd_udp_error_info *info,
    const struct sockaddr *destination, const struct sockaddr *offender,
    struct mbuf *packet, size_t offset, size_t length)
{
    struct rd_sock *owner = rd_udp_error_socket(so);
    if (!owner || !owner->recv_errors) return false;
    if (destination->sa_len > sizeof(struct sockaddr_storage) ||
        (offender && offender->sa_len > sizeof(struct sockaddr_storage)) ||
        offset > INT_MAX || length > INT_MAX) return false;
    if (owner->error_count == RD_UDP_ERROR_LIMIT) return true;
    struct rd_udp_error *record = kalloc_type(struct rd_udp_error, Z_NOWAIT | Z_ZERO);
    if (!record) return true;
    if (length) {
        record->payload = m_copym(packet, (int)offset, (int)length, M_DONTWAIT);
        if (!record->payload) {
            rd_udp_error_free(record);
            return true;
        }
    }
    record->length = length;
    record->info = *info;
    memcpy(&record->destination, destination, destination->sa_len);
    if (offender) memcpy(&record->offender, offender, offender->sa_len);
    if (owner->error_last) owner->error_last->next = record;
    else owner->error_first = record;
    owner->error_last = record;
    owner->error_count++;
    so->so_error = (u_short)info->error;
    if (so->so_flags & SOF_KNOTE) KNOTE(&so->so_klist, SO_FILT_HINT_LOCKED);
    sorwakeup(so);
    sowwakeup(so);
    return true;
}

static int
rd_udp_error_option(struct rd_sock *owner, bool set, const uint64_t a[6])
{
    struct socket *so = owner->socket;
    if (so->so_type != SOCK_DGRAM) return ENOPROTOOPT;
    int enabled;
    if (!set) {
        socket_lock(so, 1);
        enabled = owner->recv_errors;
        socket_unlock(so, 1);
        uint32_t count;
        if (copyin(a[4], &count, sizeof(count))) return EFAULT;
        count = MIN(count, (uint32_t)sizeof(enabled));
        if (count && copyout(&enabled, a[3], count)) return EFAULT;
        return copyout(&count, a[4], sizeof(count));
    }

    if (a[4] < sizeof(enabled)) return EINVAL;
    if (copyin(a[3], &enabled, sizeof(enabled))) return EFAULT;
    struct rd_udp_error *removed = NULL;
    socket_lock(so, 1);
    owner->recv_errors = enabled != 0;
    if (!enabled) {
        removed = owner->error_first;
        owner->error_first = owner->error_last = NULL;
        owner->error_count = 0;
    }
    socket_unlock(so, 1);
    rd_udp_error_dispose(removed);
    return 0;
}

struct rd_error_cmsg {
    uint64_t length;
    int32_t level, type;
    uint32_t error;
    uint8_t origin, icmp_type, icmp_code, pad;
    uint32_t detail, data;
    /* Includes the four bytes of Linux CMSG_SPACE padding for IPv6. */
    unsigned char offender[32];
};
_Static_assert(sizeof(struct rd_error_cmsg) == 64, "Linux UDP error control size");
_Static_assert(offsetof(struct rd_error_cmsg, offender) == 32, "Linux UDP error offender offset");

static int
rd_udp_error_receive(struct rd_sock *owner, uio_t uio, struct rd_sock_msg *msg,
    user_addr_t message_address, bool full_length, int64_t *result)
{
    struct socket *so = owner->socket;
    socket_lock(so, 1);
    struct rd_udp_error *record = owner->error_first;
    if (record) {
        owner->error_first = record->next;
        if (!owner->error_first) owner->error_last = NULL;
        owner->error_count--;
        so->so_error = owner->error_first ? (u_short)owner->error_first->info.error : 0;
    }
    socket_unlock(so, 1);
    if (!record) return EWOULDBLOCK;

    size_t copied = MIN((size_t)uio_resid(uio), record->length);
    msg->flags = RD_MSG_ERRQUEUE | (copied < record->length ? 0x20 : 0);
    *result = full_length ? record->length : copied;
    int error = 0;
    size_t remaining = copied;
    for (struct mbuf *m = record->payload; m && remaining && !error; m = m->m_next) {
        size_t bytes = MIN((size_t)m->m_len, remaining);
        error = uiomove(mtod(m, void *), (int)bytes, uio);
        remaining -= bytes;
    }
    if (!error && msg->name) {
        error = rd_sock_name((struct sockaddr *)&record->destination, msg->name, message_address + 8);
    }
    bool ipv6 = record->destination.ss_family == AF_INET6;
    uint32_t addr_length = ipv6 ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in);
    size_t needed = offsetof(struct rd_error_cmsg, offender) + addr_length;
    size_t available = msg->control ? (size_t)msg->controllen : 0;
    struct rd_error_cmsg cmsg = {
        .length = MIN(available, needed),
        .level = ipv6 ? 41 : 0,
        .type = ipv6 ? RD_IPV6_RECVERR : RD_IP_RECVERR,
        .error = (uint32_t)rd_linux_socket_errno(record->info.error),
        .origin = ipv6 ? 3 : 2,
        .icmp_type = record->info.type,
        .icmp_code = record->info.code,
        .detail = record->info.detail,
    };
    if (!error && record->offender.ss_family) {
        error = rd_sock_encode_inet_address((struct sockaddr *)&record->offender,
            cmsg.offender, &addr_length);
    }
    size_t space = MIN(available, (needed + 7) & ~7UL);
    msg->controllen = space >= 16 ? space : 0;
    if (space < needed) msg->flags |= 8;
    if (!error && msg->controllen) error = copyout(&cmsg, msg->control, (size_t)msg->controllen);
    if (!error && (copyout(&msg->controllen, message_address + 40, 8) ||
        copyout(&msg->flags, message_address + 48, 4))) error = EFAULT;
    rd_udp_error_free(record);
    return error;
}
