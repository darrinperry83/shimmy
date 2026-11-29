/* Translate Linux arm64 IPv4/IPv6 socket addresses at the entry boundary.
 * Payload data stays on the native TCP/UDP socket and sockbuf paths. */
#include <net/if.h>
#include <net/kpi_interface.h>
#include <netinet/in_pcb.h>
#include <netinet/tcp.h>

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

enum {
    RD_SOL_SOCKET=1,
    RD_SO_PRIORITY=12,
    RD_IP_TOS=1, RD_IP_TTL=2, RD_IP_PKTINFO=8, RD_IP_MTU_DISCOVER=10,
    RD_IP_RECVTTL=12, RD_IP_FREEBIND=15,
    RD_IP_MULTICAST_IF=32, RD_IP_MULTICAST_TTL=33, RD_IP_MULTICAST_LOOP=34,
    RD_IP_ADD_MEMBERSHIP=35, RD_IP_DROP_MEMBERSHIP=36,
    RD_IP_UNICAST_IF=50, RD_IPV6_UNICAST_IF=76,
    RD_IPV6_MULTICAST_IF=17, RD_IPV6_MULTICAST_HOPS=18, RD_IPV6_MULTICAST_LOOP=19,
    RD_IPV6_JOIN_GROUP=20, RD_IPV6_LEAVE_GROUP=21, RD_IPV6_V6ONLY=26,
    RD_IPV6_UNICAST_HOPS=16, RD_IPV6_RECVPKTINFO=49, RD_IPV6_RECVHOPLIMIT=51,
    RD_IPV6_PKTINFO=50, RD_IPV6_HOPLIMIT=52,
    RD_SO_BINDTODEVICE=25, RD_SO_BINDTOIFINDEX=62,
};

static int
rd_inet_native_option(int family, uint64_t level, uint64_t name)
{
    if (family!=AF_INET && family!=AF_INET6) return 0;
    if (level==IPPROTO_IP && family==AF_INET) {
        switch (name) {
        case RD_IP_TOS: return IP_TOS;
        case RD_IP_TTL: return IP_TTL;
        case RD_IP_PKTINFO: return IP_PKTINFO;
        case RD_IP_MTU_DISCOVER: return IP_DONTFRAG;
        case RD_IP_RECVTTL: return IP_RECVTTL;
        case RD_IP_MULTICAST_IF: return IP_MULTICAST_IF;
        case RD_IP_MULTICAST_TTL: return IP_MULTICAST_TTL;
        case RD_IP_MULTICAST_LOOP: return IP_MULTICAST_LOOP;
        case RD_IP_ADD_MEMBERSHIP: return IP_ADD_MEMBERSHIP;
        case RD_IP_DROP_MEMBERSHIP: return IP_DROP_MEMBERSHIP;
        default: return 0;
        }
    }
    if (level==IPPROTO_IPV6 && family==AF_INET6) {
        switch (name) {
        case RD_IPV6_UNICAST_HOPS: return IPV6_UNICAST_HOPS;
        case RD_IPV6_MULTICAST_IF: return IPV6_MULTICAST_IF;
        case RD_IPV6_MULTICAST_HOPS: return IPV6_MULTICAST_HOPS;
        case RD_IPV6_MULTICAST_LOOP: return IPV6_MULTICAST_LOOP;
        case RD_IPV6_JOIN_GROUP: return IPV6_JOIN_GROUP;
        case RD_IPV6_LEAVE_GROUP: return IPV6_LEAVE_GROUP;
        case RD_IPV6_V6ONLY: return IPV6_V6ONLY;
        case RD_IPV6_RECVHOPLIMIT: return IPV6_RECVHOPLIMIT;
        case RD_IPV6_RECVPKTINFO: return IPV6_RECVPKTINFO;
        default: return 0;
        }
    }
    if (level==IPPROTO_TCP && name==1) return TCP_NODELAY;
    return 0;
}

static int
rd_inet_check_option(struct socket *so, struct sockopt *option)
{
#if CONFIG_MACF_SOCKET_SUBSET
    kauth_cred_t cred=kauth_cred_get();
    return option->sopt_dir==SOPT_SET?mac_socket_check_setsockopt(cred,so,option):
        mac_socket_check_getsockopt(cred,so,option);
#else
    (void)so;
    (void)option;
    return 0;
#endif
}

static int
rd_inet_option(proc_t p, struct socket *so, bool set, int name, const uint64_t args[6])
{
    uint32_t length=(uint32_t)args[4];
    if (!set && copyin(args[4],&length,sizeof(length))) return EFAULT;
    struct sockopt option={
        .sopt_dir=set?SOPT_SET:SOPT_GET,.sopt_level=(int)args[1],.sopt_name=name,
        .sopt_val=args[3],.sopt_valsize=length,.sopt_p=p,
    };
    bool ipv4=option.sopt_level==IPPROTO_IP;
    struct group_req group={};
    int scalar=0;
    bool mtu_discovery=ipv4&&name==IP_DONTFRAG;
    if (mtu_discovery) {
        /* DONT has a native equivalent. The other Linux PMTU policies
         * have route-cache semantics that the native DF bit cannot express. */
        if (length<sizeof(scalar)) return EINVAL;
        if (set && copyin(args[3],&scalar,sizeof(scalar))) return EFAULT;
        if (scalar) return scalar<0||scalar>5?EINVAL:ENOTSUP;
        option.sopt_val=CAST_USER_ADDR_T(&scalar);
        option.sopt_valsize=sizeof(scalar);
        option.sopt_p=kernproc;
    } else if (ipv4 && set && (name==IP_ADD_MEMBERSHIP||name==IP_DROP_MEMBERSHIP) &&
        length>=sizeof(struct ip_mreqn)) {
        struct ip_mreqn request;
        if (copyin(args[3],&request,sizeof(request))) return EFAULT;
        if (request.imr_ifindex<0) return ENODEV;
        if (request.imr_ifindex) {
            /* Darwin's legacy membership takes an address only. The RFC
             * 3678 form preserves Linux's explicit interface index. */
            struct sockaddr_in address={.sin_len=sizeof(address),.sin_family=AF_INET,
                .sin_addr=request.imr_multiaddr};
            group.gr_interface=(uint32_t)request.imr_ifindex;
            memcpy(&group.gr_group,&address,sizeof(address));
            option.sopt_name=name==IP_ADD_MEMBERSHIP?MCAST_JOIN_GROUP:MCAST_LEAVE_GROUP;
            option.sopt_val=CAST_USER_ADDR_T(&group);
            option.sopt_valsize=sizeof(group);
            option.sopt_p=kernproc;
        }
    } else if (ipv4 && set && (name==IP_MULTICAST_TTL||name==IP_MULTICAST_LOOP)) {
        if (!length) return EINVAL;
        if (copyin(args[3],&scalar,length<sizeof(scalar)?1:sizeof(scalar))) return EFAULT;
        if (name==IP_MULTICAST_LOOP) scalar=!!scalar;
        else if (scalar==-1) scalar=IP_DEFAULT_MULTICAST_TTL;
        option.sopt_val=CAST_USER_ADDR_T(&scalar);
        option.sopt_valsize=sizeof(scalar);
        option.sopt_p=kernproc;
    }
    int error=rd_inet_check_option(so,&option);
    if (!error) error=set?sosetoptlock(so,&option,1):sogetoptlock(so,&option,1);
    if (!error && !set && mtu_discovery) {
        if (scalar) return ENOTSUP;
        if (copyout(&scalar,args[3],sizeof(scalar))) return EFAULT;
    }
    length=(uint32_t)option.sopt_valsize;
    return error||set?error:copyout(&length,args[4],sizeof(length));
}

static int
rd_inet_priority_or_freebind(struct rd_sock *owner, struct socket *so, bool set,
    const uint64_t args[6])
{
    bool priority=args[1]==RD_SOL_SOCKET;
    int32_t value=0;
    uint32_t length=(uint32_t)args[4];
    if (set) {
        if (!length || (priority && length<sizeof(value))) return EINVAL;
        if (length>=sizeof(value)) {
            if (copyin(args[3],&value,sizeof(value))) return EFAULT;
        } else {
            uint8_t enabled;
            if (copyin(args[3],&enabled,sizeof(enabled))) return EFAULT;
            value=enabled;
        }
        if (priority && (uint32_t)value>6) {
            kauth_cred_t cred=kauth_cred_get();
            if (!rd_linux_cap_authorize(cred,RDXNU_CAP_NET_RAW) &&
                !rd_linux_cap_authorize(cred,RDXNU_CAP_NET_ADMIN)) return EPERM;
        }
    } else if (copyin(args[4],&length,sizeof(length))) {
        return EFAULT;
    }

    /* Use native queue classes for the 802.1D priorities. Larger Linux
     * classifier values still round-trip without inventing a Darwin class. */
    static const int classes[]={SO_TC_BE,SO_TC_BK,SO_TC_BK,SO_TC_BE,
        SO_TC_VI,SO_TC_VI,SO_TC_VO,SO_TC_CTL};
    int native_value=value;
    if (priority) {
        native_value=(uint32_t)value<sizeof(classes)/sizeof(classes[0])?
            classes[value]:SO_TC_BE;
    }
    struct sockopt option={
        .sopt_dir=set?SOPT_SET:SOPT_GET,.sopt_level=priority?SOL_SOCKET:IPPROTO_IP,
        .sopt_name=priority?SO_TRAFFIC_CLASS:RD_IP_FREEBIND,
        .sopt_val=CAST_USER_ADDR_T(&native_value),.sopt_valsize=sizeof(native_value),
        .sopt_p=kernproc,
    };
    int error=rd_inet_check_option(so,&option);
    if (error) return error;
    socket_lock(so,1);
    if (priority) {
        if (set) {
            error=sosetoptlock(so,&option,0);
            if (!error) owner->priority=value;
        } else {
            value=owner->priority;
        }
    } else {
        struct inpcb *pcb=sotoinpcb(so);
        if (!pcb) {
            error=EINVAL;
        } else if (set) {
            if (value) pcb->inp_flags2|=INP2_RDXNU_FREEBIND;
            else pcb->inp_flags2&=~INP2_RDXNU_FREEBIND;
        } else {
            value=(pcb->inp_flags2&INP2_RDXNU_FREEBIND)!=0;
        }
    }
    socket_unlock(so,1);
    if (error || set) return error;
    length=MIN(length,(uint32_t)sizeof(value));
    if (length && copyout(&value,args[3],length)) return EFAULT;
    return copyout(&length,args[4],sizeof(length));
}

static int
rd_inet_ifindex(struct rd_sock *owner, struct socket *so, bool set, const uint64_t args[6])
{
    bool unicast=args[1]!=RD_SOL_SOCKET;
    bool by_name=!unicast && args[2]==RD_SO_BINDTODEVICE;
    uint32_t index=0;
    char name[IFNAMSIZ]={};
    uint32_t length=(uint32_t)args[4];
    if (set) {
        if (by_name) {
            size_t copy=MIN(args[4],sizeof(name)-1);
            if (copy && copyin(args[3],name,copy)) return EFAULT;
            if (*name) {
                ifnet_t interface;
                if (ifnet_find_by_name(name,&interface)) return ENODEV;
                index=ifnet_index(interface);
                ifnet_release(interface);
            }
        } else {
            if (args[4]<sizeof(index) || (unicast && args[4]!=sizeof(index))) return EINVAL;
            if (copyin(args[3],&index,sizeof(index))) return EFAULT;
            if (unicast) index=ntohl(index);
            if (index>INT32_MAX) return unicast?EADDRNOTAVAIL:EINVAL;
        }
    } else if (copyin(args[4],&length,sizeof(length))) {
        return EFAULT;
    }

    bool ipv4=SOCK_DOM(so)==AF_INET;
    uint32_t native_index=0;
    struct sockopt option={
        .sopt_dir=set?SOPT_SET:SOPT_GET,.sopt_level=ipv4?IPPROTO_IP:IPPROTO_IPV6,
        .sopt_name=ipv4?IP_BOUND_IF:IPV6_BOUND_IF,.sopt_val=CAST_USER_ADDR_T(&native_index),
        .sopt_valsize=sizeof(native_index),.sopt_p=kernproc,
    };
    int error=rd_inet_check_option(so,&option);
    if (error) return error;
    socket_lock(so,1);
    struct inpcb *pcb=sotoinpcb(so);
    if (!pcb) {
        error=EINVAL;
    } else {
        ifnet_t interface=(pcb->inp_flags2&INP2_RDXNU_BIND_IF)?pcb->inp_boundifp:NULL;
        uint32_t bound=interface?ifnet_index(interface):0;
        if (set) {
            if (unicast && bound && index) error=EINVAL;
            else if (!unicast && bound && index!=bound &&
                !rd_linux_cap_authorize(kauth_cred_get(),RDXNU_CAP_NET_RAW)) error=EPERM;
            if (!error) {
                /* Explicit bind takes precedence. XNU's scoped route lookup
                 * uses the effective interface, while ingress sees only bind. */
                uint32_t next_bound=unicast?bound:index;
                uint32_t outgoing=unicast?index:owner->unicast_if;
                native_index=next_bound?next_bound:outgoing;
                error=sosetoptlock(so,&option,0);
                if (!error && (pcb->inp_boundifp?ifnet_index(pcb->inp_boundifp):0)!=native_index) {
                    error=ENOTSUP;
                }
                if (!error) {
                    owner->unicast_if=outgoing;
                    if (next_bound) pcb->inp_flags2|=INP2_RDXNU_BIND_IF;
                    else pcb->inp_flags2&=~INP2_RDXNU_BIND_IF;
                }
            }
        } else if (unicast) {
            index=htonl(owner->unicast_if);
        } else {
            index=bound;
        }
        if (!set && by_name && interface) {
            int size=snprintf(name,sizeof(name),"%s%u",ifnet_name(interface),ifnet_unit(interface));
            if (size<0 || size>=sizeof(name)) error=EIO;
        }
    }
    socket_unlock(so,1);
    if (error || set) return error==ENXIO?(unicast?EADDRNOTAVAIL:ENODEV):error;
    if (by_name) {
        uint32_t size=index?(uint32_t)strlen(name)+1:0;
        if (length<size) return EINVAL;
        if (size && copyout(name,args[3],size)) return EFAULT;
        length=size;
    } else {
        length=MIN(length,(uint32_t)sizeof(index));
        if (length && copyout(&index,args[3],length)) return EFAULT;
    }
    return copyout(&length,args[4],sizeof(length));
}
