/* Native routing snapshots and asynchronous rtnetlink notifications.
 * Related wire contracts also exist in src/netlink_route_snapshot.c. */
#include <kern/thread_call.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/if_private.h>
#include <net/if_types.h>
#include <net/kpi_interface.h>
#include <net/route.h>
#include <net/route_private.h>
#include <sys/kpi_mbuf.h>
#include <sys/sockio_private.h>
#include <sys/sysctl.h>
#include <netinet6/scope6_var.h>
#include "if_bridge.h"

struct rd_route_header { uint32_t length; uint16_t type, flags; uint32_t sequence, port; };
struct rd_route_link { uint8_t family, pad; uint16_t type; uint32_t index, flags, change; };
struct rd_route_addr { uint8_t family, prefix, flags, scope; uint32_t index; };
struct rd_route_neighbor {
    uint8_t family, pad;
    uint16_t pad2;
    uint32_t index;
    uint16_t state;
    uint8_t flags, type;
};
struct rd_route_entry {
    uint8_t family, destination_prefix, source_prefix, tos, table, protocol, scope, type;
    uint32_t flags;
};
struct rd_route_attribute { uint16_t length, type; };
_Static_assert(sizeof(struct rd_route_header)==16 && sizeof(struct rd_route_link)==16 &&
    sizeof(struct rd_route_addr)==8 && sizeof(struct rd_route_entry)==12 &&
    sizeof(struct rd_route_neighbor)==12 &&
    sizeof(struct rd_route_attribute)==4,"Linux rtnetlink layout");

/* iproute2 sends its fixed 128-byte attribute area, including zero padding. */
enum {
    RD_ROUTE_REQUEST_MAX=sizeof(struct rd_route_header)+sizeof(struct rd_route_entry)+128,
    RD_ROUTE_RESPONSE_MAX=8192, RD_ROUTE_MULTI=2,
};
enum { RD_NL_REQUEST=1, RD_NL_ACK=4, RD_NL_DUMP_FILTERED=0x20,
    RD_NL_CAPPED=0x100, RD_NL_DUMP=0x300 };
enum {
    RD_NL_ERROR=2, RD_RTM_NEWLINK=16, RD_RTM_GETLINK=18, RD_RTM_NEWADDR=20,
    RD_RTM_DELADDR=21, RD_RTM_GETADDR=22,
    RD_RTM_SETLINK=19, RD_RTM_NEWROUTE=24, RD_RTM_DELROUTE=25, RD_RTM_GETROUTE=26,
    RD_RTM_NEWNEIGH=28, RD_RTM_GETNEIGH=30, RD_RTM_GETNEXTHOP=106,
    RD_AF_BRIDGE=7, RD_AF_PACKET=17,
    RD_RT_TABLE_MAIN=254, RD_RT_TABLE_LOCAL=255,
    RD_RTA_DST=1, RD_RTA_OIF=4, RD_RTA_GATEWAY=5, RD_RTA_PRIORITY=6,
    RD_RTA_PREFSRC=7, RD_RTA_TABLE=15,
    RD_RTN_UNICAST=1, RD_RTN_LOCAL=2, RD_RTN_BROADCAST=3, RD_RTN_MULTICAST=5,
    RD_RTN_BLACKHOLE=6, RD_RTN_UNREACHABLE=7, RD_RTPROT_KERNEL=2,
    RD_RT_SCOPE_LINK=253, RD_RT_SCOPE_HOST=254,
};
enum { RD_LINK_LOWER_UP=0x10000, RD_IFLA_OPERSTATE=16, RD_IFLA_CARRIER=33 };
enum { RD_IFLA_MASTER=10, RD_IFLA_LINKINFO=18, RD_IFLA_INFO_KIND=1 };
enum { RD_NDA_DST=1, RD_NDA_LLADDR=2 };
enum { RD_NUD_INCOMPLETE=1, RD_NUD_STALE=4, RD_NUD_PERMANENT=128 };
enum { RD_OPER_UNKNOWN=0, RD_OPER_DOWN=2, RD_OPER_UP=6 };
enum { RD_EXT_FILTER_VF=1, RD_EXT_FILTER_SKIP_STATS=8, RD_EXT_FILTER_NAME_ONLY=256 };
struct rd_route_dump {
    uint8_t *bytes;
    size_t used, capacity;
    uint32_t sequence, port;
    uint16_t flags;
    int error;
};

static void
rd_route_put(struct rd_route_dump *dump, const void *data, size_t length)
{
    size_t padded = (length + 3) & ~3UL;
    if (dump->error) return;
    if (padded > dump->capacity - dump->used) {
        dump->error = ENOBUFS;
        return;
    }
    if (data) memcpy(dump->bytes + dump->used, data, length);
    dump->used += padded;
}

static void
rd_route_attr(struct rd_route_dump *dump, uint16_t type, const void *data, uint16_t length)
{
    struct rd_route_attribute attr = {sizeof(attr) + length, type};
    rd_route_put(dump, &attr, sizeof(attr));
    rd_route_put(dump, data, length);
}

static size_t
rd_route_nest(struct rd_route_dump *dump, uint16_t type)
{
    struct rd_route_attribute attr={.type=type};
    size_t start=dump->used;
    rd_route_put(dump,&attr,sizeof(attr));
    return start;
}

static void
rd_route_end_nest(struct rd_route_dump *dump, size_t start)
{
    if (dump->error) return;
    uint16_t length=(uint16_t)(dump->used-start);
    memcpy(dump->bytes+start,&length,sizeof(length));
}

static void
rd_route_header(struct rd_route_dump *dump, size_t base, uint16_t message)
{
    if (dump->error) return;
    struct rd_route_header header = {(uint32_t)(dump->used - base), message,
        dump->flags, dump->sequence, dump->port};
    memcpy(dump->bytes + base, &header, sizeof(header));
}

int rd_linux_ifname(ifnet_t, char [IFNAMSIZ]);
int rd_linux_if_set_up(ifnet_t, uint64_t, uint32_t, bool);

#if IF_BRIDGE
uint32_t rd_linux_bridge_master(ifnet_t);
#else
static uint32_t rd_linux_bridge_master(ifnet_t interface)
{
    (void)interface;
    return 0;
}
#endif

int
rd_linux_ifname(ifnet_t interface, char name[IFNAMSIZ])
{
    const char *base = ifnet_name(interface);
    if (!base) return ENODEV;
    int length = snprintf(name, IFNAMSIZ, "%s%u", base, ifnet_unit(interface));
    return length > 0 && length < IFNAMSIZ ? 0 : ENAMETOOLONG;
}

int rd_linux_interface_ioctl(proc_t,int,uint32_t,user_addr_t);

int
rd_linux_interface_ioctl(proc_t p, int fd, uint32_t request, user_addr_t address)
{
    struct fileproc *fp=NULL;
    int error=fp_get_ftype(p,fd,DTYPE_SOCKET,ENOTSOCK,&fp);
    if (error) return error;
    bool linux_socket=fp->fp_glob->fg_ops->fo_close==rd_sock_close;
    fp_drop(p,fd,fp,0);
    if (!linux_socket) return ENOTTY;

    struct {
        char name[16];
        int32_t index;
        uint8_t padding[20];
    } ifreq;
    _Static_assert(sizeof(ifreq)==40 && IFNAMSIZ==16,"Linux arm64 ifreq");
    error=copyin(address,&ifreq,sizeof(ifreq));
    if (error) return error;
    ifnet_t *interfaces=NULL;
    uint32_t count=0;
    error=ifnet_list_get(IFNET_FAMILY_ANY,&interfaces,&count);
    if (error) return error;
    error=ENODEV;
    for (uint32_t i=0;i<count;i++) {
        char name[IFNAMSIZ]={};
        if (rd_linux_ifname(interfaces[i],name)) continue;
        uint32_t index=ifnet_index(interfaces[i]);
        if (request==0x8910) { /* SIOCGIFNAME */
            if (index!=(uint32_t)ifreq.index) continue;
            memcpy(ifreq.name,name,sizeof(name));
        } else { /* SIOCGIFINDEX */
            if (strncmp(name,ifreq.name,sizeof(name))) continue;
            ifreq.index=index;
        }
        error=0;
        break;
    }
    ifnet_list_free(interfaces);
    return error?error:copyout(&ifreq,address,sizeof(ifreq));
}

void rd_linux_if_info(ifnet_t, uint16_t *, uint32_t *);

void
rd_linux_if_info(ifnet_t interface, uint16_t *link_type, uint32_t *link_flags)
{
    uint16_t flags = ifnet_flags(interface);
    uint16_t type = ifnet_type(interface);
    struct rd_route_link link = {.index=ifnet_index(interface),.type=65534};
    if (type == IFT_ETHER || type == IFT_BRIDGE) link.type=1;
    else if (type == IFT_LOOP) link.type=772;
    if (flags & IFF_UP) link.flags|=0x1;
    if (flags & IFF_BROADCAST) link.flags|=0x2;
    if (flags & IFF_LOOPBACK) link.flags|=0x8;
    if (flags & IFF_POINTOPOINT) link.flags|=0x10;
    if (flags & IFF_RUNNING) link.flags|=0x40;
    if (flags & IFF_NOARP) link.flags|=0x80;
    if (flags & IFF_PROMISC) link.flags|=0x100;
    if (flags & IFF_MULTICAST) link.flags|=0x1000;

    *link_type=link.type;
    *link_flags=link.flags;
}

static struct rd_route_link
rd_route_link_info(ifnet_t interface)
{
    struct rd_route_link link={.index=ifnet_index(interface)};
    rd_linux_if_info(interface,&link.type,&link.flags);
    return link;
}

uint8_t rd_linux_if_operstate(ifnet_t, const char *, uint32_t);

uint8_t
rd_linux_if_operstate(ifnet_t interface, const char *name, uint32_t flags)
{
    uint8_t state=RD_OPER_UNKNOWN;
    if (!(flags&IFF_UP)) {
        state=RD_OPER_DOWN;
    } else if (flags&IFF_LOOPBACK) {
        state=RD_OPER_UP;
    } else if (interface) {
        struct ifmediareq64 media={};
        strlcpy(media.ifm_name,name,sizeof(media.ifm_name));
        if (!ifnet_ioctl(interface,AF_INET,SIOCGIFMEDIA64,&media) &&
            (media.ifm_status&IFM_AVALID)) {
            state=(media.ifm_status&IFM_ACTIVE)?RD_OPER_UP:RD_OPER_DOWN;
        }
    }
    return state;
}

static void
rd_route_link_message(struct rd_route_dump *dump, struct rd_route_link link,
    const char *name, uint32_t mtu, ifnet_t interface, uint16_t message, uint32_t master)
{
    uint8_t state=message==17?RD_OPER_DOWN:rd_linux_if_operstate(interface,name,link.flags);
    uint8_t carrier=state==RD_OPER_UP;
    if (carrier) link.flags|=RD_LINK_LOWER_UP;
    size_t base = dump->used;
    rd_route_put(dump,NULL,sizeof(struct rd_route_header));
    rd_route_put(dump,&link,sizeof(link));
    rd_route_attr(dump,3,name,(uint16_t)(strlen(name)+1));
    if (mtu) rd_route_attr(dump,4,&mtu,sizeof(mtu));
    rd_route_attr(dump,RD_IFLA_OPERSTATE,&state,sizeof(state));
    if (state!=RD_OPER_UNKNOWN) rd_route_attr(dump,RD_IFLA_CARRIER,&carrier,sizeof(carrier));
    uint8_t address[32], length=interface?ifnet_addrlen(interface):0;
    if (length && length<=sizeof(address) && !ifnet_lladdr_copy_bytes(interface,address,length)) {
        rd_route_attr(dump,1,address,length);
    }
    if (master) rd_route_attr(dump,RD_IFLA_MASTER,&master,sizeof(master));
    if (interface && link.family!=RD_AF_BRIDGE && ifnet_type(interface)==IFT_BRIDGE) {
        static const char kind[]="bridge";
        size_t info=rd_route_nest(dump,RD_IFLA_LINKINFO);
        rd_route_attr(dump,RD_IFLA_INFO_KIND,kind,sizeof(kind));
        rd_route_end_nest(dump,info);
    }
    rd_route_header(dump,base,message);
}

static void
rd_route_address_bytes(struct sockaddr_storage *storage, sa_family_t family, uint8_t out[16])
{
    if (family == AF_INET) {
        struct sockaddr_in *address = (struct sockaddr_in *)storage;
        memcpy(out,&address->sin_addr,4);
    } else {
        struct sockaddr_in6 *address = (struct sockaddr_in6 *)storage;
        (void)sa6_recoverscope(address, false);
        memcpy(out,&address->sin6_addr,16);
    }
}

static int
rd_route_prefix(const uint8_t *mask, size_t length)
{
    int prefix=0;
    bool zero=false;
    for (size_t i=0;i<length;i++) for (unsigned bit=0x80;bit;bit>>=1) {
        if (!(mask[i] & bit)) zero=true;
        else if (zero) return -1;
        else prefix++;
    }
    return prefix;
}

static int
rd_route_addr_message(struct rd_route_dump *dump, uint32_t index, uint16_t flags,
    const char *name, struct sockaddr_storage *local, const struct sockaddr_storage *mask,
    struct sockaddr_storage *peer, uint16_t message)
{
    sa_family_t family=local->ss_family;
    size_t length=family==AF_INET?4:16;
    uint8_t address[16]={}, netmask[16]={}, destination[16]={};
    rd_route_address_bytes(local,family,address);
    if (family == AF_INET) memcpy(netmask,&((const struct sockaddr_in *)mask)->sin_addr,4);
    else memcpy(netmask,&((const struct sockaddr_in6 *)mask)->sin6_addr,16);
    memcpy(destination,address,length);
    if ((flags & IFF_POINTOPOINT) && peer->ss_family==family) {
        rd_route_address_bytes(peer,family,destination);
    }
    struct rd_route_addr info={.family=(uint8_t)rd_sock_linux_family(family),.index=index};
    int prefix=rd_route_prefix(netmask,length);
    if (prefix<0) return EINVAL;
    info.prefix=(uint8_t)prefix;
    if (flags & IFF_LOOPBACK) {
        info.scope=254;
        info.flags=0x80;
    } else if ((family==AF_INET && address[0]==169 && address[1]==254) ||
        (family==AF_INET6 && address[0]==0xfe && (address[1]&0xc0)==0x80)) {
        info.scope=253;
    }

    size_t base=dump->used;
    rd_route_put(dump,NULL,sizeof(struct rd_route_header));
    rd_route_put(dump,&info,sizeof(info));
    rd_route_attr(dump,1,destination,(uint16_t)length);
    rd_route_attr(dump,2,address,(uint16_t)length);
    if (family==AF_INET) {
        rd_route_attr(dump,3,name,(uint16_t)(strlen(name)+1));
        if ((flags&IFF_BROADCAST) && peer->ss_family==AF_INET) {
            const struct sockaddr_in *broadcast=(const struct sockaddr_in *)peer;
            rd_route_attr(dump,4,&broadcast->sin_addr,sizeof(broadcast->sin_addr));
        }
    }
    uint32_t address_flags=info.flags;
    rd_route_attr(dump,8,&address_flags,sizeof(address_flags));
    rd_route_header(dump,base,message);
    return dump->error;
}

static int
rd_route_interface_snapshot(struct rd_route_dump *dump, bool links, uint8_t family, uint32_t index)
{
    ifnet_t *interfaces=NULL;
    uint32_t count=0;
    bool matched=index==0;
    int error=ifnet_list_get(IFNET_FAMILY_ANY,&interfaces,&count);
    if (error) return error;
    for (uint32_t i=0; i<count && !dump->error; i++) {
        ifnet_t interface=interfaces[i];
        if (index && index!=ifnet_index(interface)) continue;
        matched=true;
        char name[IFNAMSIZ];
        if ((error=rd_linux_ifname(interface,name))) break;
        if (links) {
            uint32_t master=rd_linux_bridge_master(interface);
            if (family==RD_AF_BRIDGE && !master) continue;
            struct rd_route_link link=rd_route_link_info(interface);
            if (family==RD_AF_BRIDGE) link.family=family;
            rd_route_link_message(dump,link,name,ifnet_mtu(interface),interface,RD_RTM_NEWLINK,master);
            continue;
        }
        ifaddr_t *addresses=NULL;
        unsigned address_count=0;
        error=ifnet_get_address_list_with_count(interface,&addresses,&address_count);
        if (error) break;
        for (unsigned j=0;j<address_count;j++) {
            sa_family_t native=ifaddr_address_family(addresses[j]);
            if ((native!=AF_INET && native!=AF_INET6) || (family && family!=rd_sock_linux_family(native))) continue;
            struct sockaddr_storage local={}, mask={}, peer={};
            error=ifaddr_address(addresses[j],(struct sockaddr *)&local,sizeof(local));
            if (!error) error=ifaddr_netmask(addresses[j],(struct sockaddr *)&mask,sizeof(mask));
            if (error) break;
            (void)ifaddr_dstaddress(addresses[j],(struct sockaddr *)&peer,sizeof(peer));
            error=rd_route_addr_message(dump,ifnet_index(interface),ifnet_flags(interface),
                name,&local,&mask,&peer,20);
            if (error) break;
        }
        ifnet_free_address_list(addresses);
        if (error) break;
    }
    ifnet_list_free(interfaces);
    return error?error:!matched?ENODEV:dump->error;
}

/* NET_RT_DUMP2 uses the native routing table reader, including its locks and
 * sockaddr scope handling. Use the kernel-buffer variant of the sysctl. */
extern int kernel_sysctl(proc_t, int *, size_t, void *, size_t *, void *, size_t);

static bool
rd_route_exportable(int flags, const struct sockaddr *gateway,
    const struct rd_ipv4_route_metadata *metadata)
{
    if (!(flags&RTF_UP)) return false;
    if (flags&(RTF_LOCAL|RTF_BROADCAST)) return true;
    if (flags&RTF_WASCLONED) return false;
    if (metadata || !(flags&RTF_LLINFO)) return true;
    /* Darwin also marks explicit on-link host routes LLINFO. Those use a
     * link-layer gateway with an interface index and no neighbor address. */
    return (flags&RTF_STATIC) && gateway && gateway->sa_family==AF_LINK &&
        gateway->sa_len>=offsetof(struct sockaddr_dl,sdl_data) &&
        ((const struct sockaddr_dl *)gateway)->sdl_alen==0;
}

static int
rd_route_table_message(struct rd_route_dump *dump, int flags, uint32_t index,
    struct sockaddr_storage *dst, const struct sockaddr_storage *netmask,
    struct sockaddr_storage *gw, uint32_t table, uint16_t message,
    const struct rd_ipv4_route_metadata *metadata)
{
    sa_family_t family=dst->ss_family;
    if (family!=AF_INET && family!=AF_INET6) return 0;
    size_t length=family==AF_INET?4:16;
    uint32_t route_table=flags&(RTF_LOCAL|RTF_BROADCAST)?RD_RT_TABLE_LOCAL:RD_RT_TABLE_MAIN;
    if (table && table!=route_table) return 0;
    uint8_t destination[16]={}, mask[16]={}, gateway[16]={};
    rd_route_address_bytes(dst,family,destination);
    /* Routing masks may be shortened and carry no sa_family. */
    if (family==AF_INET) memcpy(mask,&((const struct sockaddr_in *)netmask)->sin_addr,length);
    else memcpy(mask,&((const struct sockaddr_in6 *)netmask)->sin6_addr,length);
    int prefix=flags&RTF_HOST?(int)length*8:rd_route_prefix(mask,length);
    if (prefix<0) return 0;
    bool through_gateway=(flags&RTF_GATEWAY) && gw->ss_family==family;
    if (through_gateway) rd_route_address_bytes(gw,family,gateway);

    struct rd_route_entry entry={
        .family=(uint8_t)rd_sock_linux_family(family),.destination_prefix=(uint8_t)prefix,
        .table=(uint8_t)route_table,
        .protocol=(flags&(RTF_GATEWAY|RTF_STATIC))?0:RD_RTPROT_KERNEL,
        .type=RD_RTN_UNICAST,.scope=through_gateway?0:RD_RT_SCOPE_LINK,
    };
    if (flags&RTF_LOCAL) {
        entry.type=RD_RTN_LOCAL;
        entry.scope=RD_RT_SCOPE_HOST;
    } else if (flags&RTF_BROADCAST) entry.type=RD_RTN_BROADCAST;
    else if (flags&RTF_MULTICAST) entry.type=RD_RTN_MULTICAST;
    else if (flags&RTF_BLACKHOLE) entry.type=RD_RTN_BLACKHOLE;
    else if (flags&RTF_REJECT) entry.type=RD_RTN_UNREACHABLE;
    if (metadata) {
        entry.protocol=metadata->protocol;
        entry.scope=metadata->scope;
        /* Failed neighbor resolution does not change the Linux route type. */
        if (flags&RTF_LLINFO) entry.type=RD_RTN_UNICAST;
    }

    size_t base=dump->used;
    rd_route_put(dump,NULL,sizeof(struct rd_route_header));
    rd_route_put(dump,&entry,sizeof(entry));
    rd_route_attr(dump,RD_RTA_TABLE,&route_table,sizeof(route_table));
    if (prefix) rd_route_attr(dump,RD_RTA_DST,destination,(uint16_t)length);
    if (index) rd_route_attr(dump,RD_RTA_OIF,&index,sizeof(index));
    if (through_gateway) rd_route_attr(dump,RD_RTA_GATEWAY,gateway,(uint16_t)length);
    if (metadata && metadata->priority)
        rd_route_attr(dump,RD_RTA_PRIORITY,&metadata->priority,sizeof(metadata->priority));
    if (metadata && metadata->preferred)
        rd_route_attr(dump,RD_RTA_PREFSRC,&metadata->preferred,sizeof(metadata->preferred));
    rd_route_header(dump,base,message);
    return dump->error;
}

static int
rd_route_neighbor_message(struct rd_route_dump *dump, const struct rt_msghdr2 *header,
    struct sockaddr_storage *dst, const struct sockaddr_storage *gateway, uint32_t index)
{
    int flags=header->rtm_flags;
    if (!(flags&RTF_UP) || !(flags&RTF_LLINFO) ||
        (flags&(RTF_GATEWAY|RTF_LOCAL|RTF_BROADCAST|RTF_MULTICAST)) ||
        (index && header->rtm_index!=index) ||
        (dst->ss_family!=AF_INET && dst->ss_family!=AF_INET6) ||
        gateway->ss_family!=AF_LINK) return 0;

    const struct sockaddr_dl *link=(const struct sockaddr_dl *)gateway;
    size_t offset=offsetof(struct sockaddr_dl,sdl_data)+link->sdl_nlen;
    if (offset+link->sdl_alen>link->sdl_len) return EIO;
    if ((flags&RTF_STATIC) && !link->sdl_alen && !header->rtm_rmx.rmx_expire) return 0;
    /* The routing snapshot exposes resolution and expiry. A dynamic
     * resolved entry can be used, but the snapshot does not prove reachability. */
    uint16_t state=!link->sdl_alen?RD_NUD_INCOMPLETE:
        header->rtm_rmx.rmx_expire?RD_NUD_STALE:RD_NUD_PERMANENT;
    struct rd_route_neighbor message={
        .family=(uint8_t)rd_sock_linux_family(dst->ss_family),
        .index=header->rtm_index,.state=state,.type=RD_RTN_UNICAST,
    };
    uint8_t address[16];
    rd_route_address_bytes(dst,dst->ss_family,address);
    size_t base=dump->used;
    rd_route_put(dump,NULL,sizeof(struct rd_route_header));
    rd_route_put(dump,&message,sizeof(message));
    rd_route_attr(dump,RD_NDA_DST,address,dst->ss_family==AF_INET?4:16);
    if (link->sdl_alen) {
        static const uint8_t zero[sizeof(struct sockaddr_storage)]={};
        const uint8_t *mac=(const uint8_t *)gateway+offset;
        /* A scrubbed native address carries no usable link-layer identity. */
        if (bcmp(mac,zero,link->sdl_alen))
            rd_route_attr(dump,RD_NDA_LLADDR,mac,link->sdl_alen);
    }
    rd_route_header(dump,base,RD_RTM_NEWNEIGH);
    return dump->error;
}

static int
rd_route_neighbor_entry(struct rd_route_dump *dump, const struct rt_msghdr2 *header,
    const uint8_t *cursor, size_t remaining, uint32_t index)
{
    struct sockaddr_storage addresses[3]={};
    for (unsigned i=0;i<=RTAX_NETMASK;i++) {
        if (!(header->rtm_addrs & (1U<<i))) continue;
        if (remaining<4) return EIO;
        size_t length=cursor[0], padded=length?(length+3)&~3UL:4;
        if (padded>remaining || length>sizeof(addresses[i])) return EIO;
        if (i==RTAX_DST && length<2) return EIO;
        memcpy(&addresses[i],cursor,length);
        cursor+=padded;
        remaining-=padded;
    }
    return rd_route_neighbor_message(dump,header,&addresses[RTAX_DST],&addresses[RTAX_GATEWAY],index);
}

struct rd_route_walk { struct rd_route_dump *dump; uint32_t table; };

int rd_linux_rtnl_route_row(void *, uint32_t, int, const struct sockaddr *,
    const struct sockaddr *, const struct sockaddr *, const struct rd_ipv4_route_metadata *);
int rd_linux_rtnl_walk_routes(int, void *);

int
rd_linux_rtnl_route_row(void *context, uint32_t index, int flags, const struct sockaddr *dst,
    const struct sockaddr *mask, const struct sockaddr *gateway,
    const struct rd_ipv4_route_metadata *metadata)
{
    if (!dst || !rd_route_exportable(flags,gateway,metadata)) return 0;
    struct rd_route_walk *walk=context;
    struct sockaddr_storage local={}, netmask={}, peer={};
    memcpy(&local,dst,MIN(dst->sa_len,sizeof(local)));
    if (mask) memcpy(&netmask,mask,MIN(mask->sa_len,sizeof(netmask)));
    if (gateway && gateway->sa_family==dst->sa_family)
        memcpy(&peer,gateway,MIN(gateway->sa_len,sizeof(peer)));
    return rd_route_table_message(walk->dump,flags,index,&local,&netmask,&peer,walk->table,
        RD_RTM_NEWROUTE,metadata);
}

static int
rd_route_table_snapshot(proc_t p, struct rd_route_dump *dump, uint8_t family,
    uint32_t selector, bool neighbors)
{
    int mib[]={CTL_NET,PF_ROUTE,0,family==2?AF_INET:family==10?AF_INET6:0,NET_RT_DUMP2,0};
    size_t count=sizeof(mib)/sizeof(*mib), required=0;
#if CONFIG_MACF
    /* The in-kernel sysctl path does not apply the caller's syscall policy. */
    char name[64];
    snprintf(name,sizeof(name),"net.routetable.0.%d.%d.0",mib[3],NET_RT_DUMP2);
    int policy=mac_system_check_sysctlbyname(kauth_cred_get(),name,mib,(u_int)count,0,0,0,0);
    if (policy) return policy;
#endif
    if (!neighbors) {
        struct rd_route_walk walk={.dump=dump,.table=selector};
        return rd_linux_rtnl_walk_routes(mib[3],&walk);
    }
    int error=kernel_sysctl(p,mib,count,NULL,&required,NULL,0);
    if (error || !required) return error;
    enum { RD_NATIVE_ROUTE_LIMIT=256*1024 };
    if (required>RD_NATIVE_ROUTE_LIMIT) return ENOBUFS;
    /* Keep headroom for entries appearing between sizing and copying. */
    size_t capacity=MIN(required+4096,RD_NATIVE_ROUTE_LIMIT), used=capacity;
    uint8_t *snapshot=kalloc_data(capacity,Z_WAITOK);
    if (!snapshot) return ENOMEM;
    error=kernel_sysctl(p,mib,count,snapshot,&used,NULL,0);
    if (!error && used>capacity) error=ENOBUFS;
    for (size_t off=0;!error && off<used;) {
        struct rt_msghdr2 header;
        if (used-off<sizeof(header)) {
            error=EIO;
            break;
        }
        memcpy(&header,snapshot+off,sizeof(header));
        if (header.rtm_msglen<sizeof(header) || header.rtm_msglen>used-off ||
            header.rtm_version!=RTM_VERSION || header.rtm_type!=RTM_GET2) {
            error=EIO;
            break;
        }
        error=rd_route_neighbor_entry(dump,&header,snapshot+off+sizeof(header),
            header.rtm_msglen-sizeof(header),selector);
        off+=header.rtm_msglen;
    }
    kfree_data(snapshot,capacity);
    return error;
}

static int
rd_route_parse_dump(const uint8_t *bytes, const struct rd_route_header *header,
    uint8_t *family, uint32_t *selector, bool strict)
{
    size_t length=header->length;
    if (header->flags!=(RD_NL_REQUEST|RD_NL_DUMP) &&
        header->flags!=(RD_NL_REQUEST|RD_NL_ACK|RD_NL_DUMP)) return ENOTSUP;
    bool links=header->type==RD_RTM_GETLINK, routes=header->type==RD_RTM_GETROUTE;
    bool neighbors=header->type==RD_RTM_GETNEIGH, nexthops=header->type==RD_RTM_GETNEXTHOP;
    if (!links && !routes && !neighbors && !nexthops && header->type!=RD_RTM_GETADDR)
        return ENOTSUP;
    size_t fields=links?sizeof(struct rd_route_link):
        routes?sizeof(struct rd_route_entry):neighbors?sizeof(struct rd_route_neighbor):
        sizeof(struct rd_route_addr);
    /* rtnetlink route dumps accept both the legacy rtgenmsg and rtmsg. */
    if (routes && length==sizeof(*header)+1) fields=1;
    if (length<sizeof(*header)+fields) return EINVAL;
    *family=bytes[sizeof(*header)];
    if (*family!=0 && *family!=2 && *family!=10 &&
        !(links && (*family==RD_AF_BRIDGE || *family==RD_AF_PACKET))) return ENOTSUP;
    size_t basic=sizeof(*header)+fields;
    if (header->type==RD_RTM_GETADDR) {
        struct rd_route_addr filter;
        memcpy(&filter,bytes+sizeof(*header),sizeof(filter));
        if (length!=basic || filter.prefix || filter.flags || filter.scope) return ENOTSUP;
        /* Linux applies ifa_index to address dumps when strict checking is enabled. */
        if (strict) *selector=filter.index;
        return 0;
    }
    if (neighbors) {
        struct rd_route_neighbor filter;
        memcpy(&filter,bytes+sizeof(*header),sizeof(filter));
        if (length!=basic || filter.pad || filter.pad2 || filter.state ||
            filter.flags || filter.type || (int32_t)filter.index<0) return ENOTSUP;
        *selector=filter.index;
        return 0;
    }
    if (routes) {
        if (fields==1) return 0;
        struct rd_route_entry filter;
        memcpy(&filter,bytes+sizeof(*header),sizeof(filter));
        *selector=filter.table;
        if (filter.destination_prefix || filter.source_prefix || filter.tos ||
            filter.protocol || filter.scope || filter.type || filter.flags) return ENOTSUP;
        if (length==basic) return 0;
        if (length!=basic+8) return ENOTSUP;
        struct rd_route_attribute attr;
        memcpy(&attr,bytes+basic,sizeof(attr));
        if (attr.type!=RD_RTA_TABLE || attr.length!=8) return ENOTSUP;
        memcpy(selector,bytes+basic+sizeof(attr),sizeof(*selector));
        return 0;
    }
    const uint8_t zeros[sizeof(struct rd_route_link)]={};
    if (memcmp(bytes+sizeof(*header)+1,zeros,fields-1)) return ENOTSUP;
    if (length==basic) return 0;
    if (!links || length!=basic+8) return ENOTSUP;
    struct rd_route_attribute attr;
    uint32_t mask;
    memcpy(&attr,bytes+basic,sizeof(attr));
    memcpy(&mask,bytes+basic+sizeof(attr),sizeof(mask));
    /* iproute2 requests VF metadata and may ask to omit statistics. Neither
     * appears in this read-only snapshot. */
    return attr.type==29 && attr.length==8 && !(mask&~(RD_EXT_FILTER_VF|RD_EXT_FILTER_SKIP_STATS)) ? 0 : ENOTSUP;
}

struct rd_route_link_query {
    struct rd_route_header header;
    uint32_t index;
    char name[IFNAMSIZ];
    bool alternate;
};

static int
rd_route_parse_getlink(const uint8_t *bytes, struct rd_route_link_query *query)
{
    size_t offset=sizeof(query->header)+sizeof(struct rd_route_link);
    if (query->header.length<offset) return EINVAL;
    struct rd_route_link link;
    memcpy(&link,bytes+sizeof(query->header),sizeof(link));
    /* A family-qualified interface lookup still returns the same link record. */
    if ((link.family!=0 && link.family!=RD_AF_INET && link.family!=RD_AF_INET6 &&
         link.family!=RD_AF_PACKET) || link.index>INT32_MAX) return EINVAL;
    query->index=link.index;
    while (offset<query->header.length) {
        size_t remaining=query->header.length-offset;
        struct rd_route_attribute attr;
        if (remaining<sizeof(attr)) return EINVAL;
        memcpy(&attr,bytes+offset,sizeof(attr));
        size_t padded=(attr.length+3U)&~3U;
        if (attr.length<sizeof(attr) || padded>remaining) return EINVAL;
        const uint8_t *value=bytes+offset+sizeof(attr);
        size_t size=attr.length-sizeof(attr);
        if (attr.type==3 || attr.type==53) { /* IFLA_IFNAME or IFLA_ALT_IFNAME */
            if (query->name[0] || query->alternate || size<2 || !value[0] ||
                memchr(value,0,size)!=value+size-1) return EINVAL;
            if (attr.type==53) query->alternate=true;
            else if (size>sizeof(query->name)) return EINVAL;
            else memcpy(query->name,value,size);
        } else if (attr.type==29 && size==sizeof(uint32_t)) { /* IFLA_EXT_MASK */
            uint32_t mask;
            memcpy(&mask,value,sizeof(mask));
            if (mask&~(RD_EXT_FILTER_VF|RD_EXT_FILTER_SKIP_STATS|RD_EXT_FILTER_NAME_ONLY)) return ENOTSUP;
        } else {
            return ENOTSUP;
        }
        offset+=padded;
    }
    return query->index || query->name[0] || query->alternate ? 0 : EINVAL;
}

static int
rd_route_queue(struct rd_uevent *endpoint, struct mbuf *data, uint32_t group)
{
    struct rd_sock_netlink_source source={.group=group};
    struct rd_sock_cred root={};
    return rd_netlink_queue(endpoint,data,source,&root);
}

static int
rd_route_send_dump(struct rd_uevent *endpoint, const struct rd_route_dump *dump)
{
    if (dump->error) return dump->error;
    struct mbuf *data=m_gethdr(M_WAIT,MT_DATA);
    if (!data) return ENOBUFS;
    int error=mbuf_copyback(data,0,dump->used,dump->bytes,MBUF_WAITOK);
    if (error) {
        m_freem(data);
        return error;
    }
    lck_mtx_lock(&rd_uevent_lock);
    bool accepted=rd_netlink_filter(endpoint,data,dump->used);
    lck_mtx_unlock(&rd_uevent_lock);
    if (!accepted) {
        m_freem(data);
        return 0;
    }
    return rd_route_queue(endpoint,data,0);
}

static int
rd_route_ack(struct rd_uevent *endpoint, const struct rd_route_header *header,
    const uint8_t *request, uint32_t port, int error)
{
    uint8_t bytes[sizeof(struct rd_route_header)+sizeof(int32_t)+
        ((RD_ROUTE_REQUEST_MAX+3)&~3)]={};
    struct rd_route_dump reply={.bytes=bytes,.capacity=sizeof(bytes),
        .sequence=header->sequence,.port=port,.flags=error?0:RD_NL_CAPPED};
    int32_t status=error?-rd_linux_socket_errno(error):0;
    rd_route_put(&reply,NULL,sizeof(struct rd_route_header));
    rd_route_put(&reply,&status,sizeof(status));
    rd_route_put(&reply,request,error?header->length:sizeof(*header));
    rd_route_header(&reply,0,RD_NL_ERROR);
    return rd_route_send_dump(endpoint,&reply);
}

static void rd_route_flush_events(void);

static int
rd_route_mutate(proc_t p, struct rd_uevent *endpoint,
    const struct rd_route_header *header, const uint8_t *request, uint32_t port)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    kauth_cred_t cred=kauth_cred_get();
    uint64_t generation=0;
    struct ifnet *interface=rd_linux_domain_network_interface(domain,&generation);
    int error=0;
    if (!interface || endpoint->owner->domain!=domain->identity ||
        cred->cr_rd_linux_caps.network_domain!=domain->identity ||
        !rd_linux_cap_authorize(cred,RDXNU_CAP_NET_ADMIN)) {
        error=EPERM;
    } else if (header->type==RD_RTM_NEWADDR || header->type==RD_RTM_DELADDR) {
        error=rd_route_ipv4_address(interface,generation,header,request);
    } else if (header->type==RD_RTM_NEWROUTE || header->type==RD_RTM_DELROUTE) {
        error=rd_route_ipv4_route(interface,generation,header,request);
    } else if (header->length<sizeof(*header)+sizeof(struct rd_route_link) ||
        !(header->flags&RD_NL_REQUEST)) {
        error=EINVAL;
    } else {
        struct rd_route_link link;
        memcpy(&link,request+sizeof(*header),sizeof(link));
        if ((int32_t)link.index<=0) {
            error=EINVAL;
        } else if (header->length!=sizeof(*header)+sizeof(link) ||
            (header->flags&~(RD_NL_REQUEST|RD_NL_ACK)) ||
            link.family!=AF_UNSPEC || link.change!=IFF_UP) {
            error=ENOTSUP;
        } else {
            error=rd_linux_if_set_up(interface,generation,link.index,(link.flags&IFF_UP)!=0);
        }
    }
    rd_linux_domain_release(domain);
    if (!error) rd_route_flush_events();
    return error || (header->flags&RD_NL_ACK)?
        rd_route_ack(endpoint,header,request,port,error):0;
}

static int
rd_route_getlink(struct rd_uevent *endpoint, const struct rd_route_link_query *query,
    const uint8_t *request, uint32_t port)
{
    uint8_t bytes[256]={};
    struct rd_route_dump dump={.bytes=bytes,.capacity=sizeof(bytes),
        .sequence=query->header.sequence,.port=port};
    if (!query->alternate || query->index) {
        ifnet_t *interfaces=NULL;
        uint32_t count=0;
        int error=ifnet_list_get(IFNET_FAMILY_ANY,&interfaces,&count);
        if (error) return error;
        for (uint32_t i=0;i<count;i++) {
            ifnet_t interface=interfaces[i];
            char name[IFNAMSIZ];
            if (rd_linux_ifname(interface,name)) continue;
            struct rd_route_link link=rd_route_link_info(interface);
            if (query->index ? link.index!=query->index : strcmp(name,query->name)) continue;
            rd_route_link_message(&dump,link,name,ifnet_mtu(interface),interface,RD_RTM_NEWLINK,
                rd_linux_bridge_master(interface));
            break;
        }
        ifnet_list_free(interfaces);
    }
    bool found=dump.used!=0;
    if (found) {
        int error=rd_route_send_dump(endpoint,&dump);
        if (error || !(query->header.flags&RD_NL_ACK)) return error;
    }

    return rd_route_ack(endpoint,&query->header,request,port,found?0:ENODEV);
}

static int
rd_netlink_read_kernel_request(uio_t uio, const struct rd_sock_msg *msg,
    uint64_t address_length, uint8_t request[RD_ROUTE_REQUEST_MAX],
    struct rd_route_header *header, ssize_t *request_length)
{
    if (msg->controllen) return ENOTSUP;
    if (msg->name) {
        struct rd_netlink_address target;
        if (address_length<sizeof(target)) return EINVAL;
        if (copyin(msg->name,&target,sizeof(target))) return EFAULT;
        if (target.family!=RD_AF_NETLINK) return EAFNOSUPPORT;
        if (target.port || target.groups) return ENOTSUP;
    }
    ssize_t length=uio_resid(uio);
    if (length<(ssize_t)sizeof(struct rd_route_header)+1 || length>RD_ROUTE_REQUEST_MAX) return EINVAL;
    int error=uiomove(request,(int)length,uio);
    if (error) return error;
    memcpy(header,request,sizeof(*header));
    if (header->length<sizeof(*header) || header->length>(size_t)length) return EINVAL;
    /* iproute2 can include a zeroed attribute area beyond the declared length. */
    for (size_t i=header->length;i<(size_t)length;i++) {
        if (request[i]) return EINVAL;
    }
    *request_length=length;
    return 0;
}

static int
rd_netlink_route_send(proc_t p, struct rd_uevent *endpoint, uio_t uio,
    const struct rd_sock_msg *msg, uint64_t address_length, int64_t *result)
{
    uint8_t request[RD_ROUTE_REQUEST_MAX];
    struct rd_route_link_query query={};
    ssize_t length;
    int error=rd_netlink_read_kernel_request(uio,msg,address_length,request,&query.header,&length);
    if (error) return error;
    bool single=query.header.type==RD_RTM_GETLINK &&
        (query.header.flags==RD_NL_REQUEST || query.header.flags==(RD_NL_REQUEST|RD_NL_ACK));
    bool mutate=query.header.type==RD_RTM_SETLINK || query.header.type==RD_RTM_NEWLINK ||
        query.header.type==RD_RTM_NEWADDR || query.header.type==RD_RTM_DELADDR ||
        query.header.type==RD_RTM_NEWROUTE || query.header.type==RD_RTM_DELROUTE;
    uint8_t family=0;
    uint32_t selector=0;
    if (!mutate) {
        error=single?rd_route_parse_getlink(request,&query):
            rd_route_parse_dump(request,&query.header,&family,&selector,
                os_atomic_load(&endpoint->strict_check,relaxed));
    }
    if (error) return error;
    struct rd_netlink_address local={.family=RD_AF_NETLINK};
    error=rd_uevent_bind_address(p,endpoint,&local,true);
    if (error) return error;
    if (mutate) {
        error=rd_route_mutate(p,endpoint,&query.header,request,local.port);
        if (!error) *result=length;
        return error;
    }
    if (single) {
        error=rd_route_getlink(endpoint,&query,request,local.port);
        if (!error) *result=length;
        return error;
    }

    struct rd_route_dump dump={.sequence=query.header.sequence,.port=local.port,
        .capacity=RD_ROUTE_RESPONSE_MAX,.flags=RD_ROUTE_MULTI};
    int32_t done_status=0;
    dump.bytes=kalloc_data(RD_ROUTE_RESPONSE_MAX,Z_WAITOK|Z_ZERO);
    if (!dump.bytes) return ENOMEM;
    switch (query.header.type) {
    case RD_RTM_GETROUTE:
    case RD_RTM_GETNEIGH:
        error=rd_route_table_snapshot(p,&dump,family,selector,query.header.type==RD_RTM_GETNEIGH);
        break;
    case RD_RTM_GETNEXTHOP:
        /* Darwin stores gateways on routes and has no separate nexthop IDs. */
        break;
    default:
        if (query.header.type==RD_RTM_GETADDR && selector) dump.flags|=RD_NL_DUMP_FILTERED;
        error=rd_route_interface_snapshot(&dump,query.header.type==RD_RTM_GETLINK,family,selector);
        if (error==ENODEV && (dump.flags&RD_NL_DUMP_FILTERED)) {
            done_status=-rd_linux_socket_errno(error);
            error=0;
        }
        break;
    }
    if (!error) {
        size_t base=dump.used;
        rd_route_put(&dump,NULL,sizeof(struct rd_route_header));
        rd_route_put(&dump,&done_status,sizeof(done_status));
        rd_route_header(&dump,base,3);
        error=rd_route_send_dump(endpoint,&dump);
    }
    kfree_data(dump.bytes,RD_ROUTE_RESPONSE_MAX);
    if (!error) *result=length;
    return error;
}

static int rd_netlink_generic_send(proc_t, struct rd_uevent *, uio_t,
    const struct rd_sock_msg *,uint64_t,int64_t *);

static int
rd_netlink_send(proc_t p, struct rd_uevent *endpoint, uio_t uio,
    const struct rd_sock_msg *msg, uint64_t address_length, int64_t *result)
{
    if (endpoint->protocol==RD_NETLINK_ROUTE)
        return rd_netlink_route_send(p,endpoint,uio,msg,address_length,result);
    if (endpoint->protocol==RD_NETLINK_GENERIC)
        return rd_netlink_generic_send(p,endpoint,uio,msg,address_length,result);
    return rd_uevent_send(p,endpoint,uio,msg,address_length,result);
}

/* Routing callbacks can hold XNU network locks. Copy event state into a
 * bounded queue and leave socket delivery to a kernel worker. */
struct rd_route_event {
    struct rd_route_link link;
    uint32_t mtu, group;
    int route_flags;
    uint16_t message, interface_flags;
    bool has_route_metadata;
    struct rd_ipv4_route_metadata route_metadata;
    char name[IFNAMSIZ];
    struct sockaddr_storage local, mask, peer;
};

static LCK_SPIN_DECLARE(rd_route_event_lock,&rd_sock_group);
static LCK_MTX_DECLARE(rd_route_delivery_lock,&rd_sock_group);
enum { RD_ROUTE_EVENT_LIMIT=64 };
static struct rd_route_event rd_route_events[RD_ROUTE_EVENT_LIMIT];
static unsigned rd_route_first, rd_route_count;
static uint32_t rd_route_overflow;
static thread_call_t rd_route_worker;

static bool
rd_route_subscribed(struct rd_uevent *endpoint, uint32_t groups)
{
    return endpoint->protocol==RD_NETLINK_ROUTE && (endpoint->groups&groups);
}

static void
rd_route_flush_events(void)
{
    /* Linux announces a successful mutation before acknowledging the request.
     * Drain outside the native network locks, in FIFO order with the worker. */
    lck_mtx_lock(&rd_route_delivery_lock);
    for (unsigned delivered=0;delivered<RD_ROUTE_EVENT_LIMIT;delivered++) {
        struct rd_route_event event;
        lck_spin_lock(&rd_route_event_lock);
        uint32_t overflow=rd_route_overflow;
        rd_route_overflow=0;
        bool queued=rd_route_count!=0;
        if (queued) {
            event=rd_route_events[rd_route_first];
            rd_route_first=(rd_route_first+1)%RD_ROUTE_EVENT_LIMIT;
            rd_route_count--;
        }
        lck_spin_unlock(&rd_route_event_lock);
        if (!queued && !overflow) break;

        uint8_t bytes[256]={};
        struct rd_route_dump dump={.bytes=bytes,.capacity=sizeof(bytes)};
        if (queued) {
            if (event.group==RD_ROUTE_LINK_GROUP) {
                ifnet_t interface=NULL;
                if (event.message==16 && !ifnet_find_by_name(event.name,&interface) &&
                    ifnet_index(interface)!=event.link.index) {
                    ifnet_release(interface);
                    interface=NULL;
                }
                rd_route_link_message(&dump,event.link,event.name,event.mtu,interface,event.message,
                    interface?rd_linux_bridge_master(interface):0);
                if (interface) ifnet_release(interface);
            } else if (event.group==RD_ROUTE_IPV4_ROUTE_GROUP || event.group==RD_ROUTE_IPV6_ROUTE_GROUP) {
                int error=rd_route_table_message(&dump,event.route_flags,event.link.index,
                    &event.local,&event.mask,&event.peer,0,event.message,
                    event.has_route_metadata?&event.route_metadata:NULL);
                if (error) dump.used=0;
            } else {
                int error=rd_route_addr_message(&dump,event.link.index,event.interface_flags,
                    event.name,&event.local,&event.mask,&event.peer,event.message);
                if (error) dump.used=0;
            }
        }

        lck_mtx_lock(&rd_uevent_lock);
        for (struct rd_uevent *endpoint=rd_uevents;endpoint;endpoint=endpoint->next) {
            uint32_t lost=overflow;
            if (queued && dump.used && rd_route_subscribed(endpoint,1U<<(event.group-1))) {
                struct mbuf *data=m_gethdr(M_DONTWAIT,MT_DATA);
                if (data && !mbuf_copyback(data,0,dump.used,dump.bytes,MBUF_DONTWAIT)) {
                    if (rd_netlink_filter(endpoint,data,dump.used))
                        (void)rd_route_queue(endpoint,data,event.group);
                    else
                        m_freem(data);
                } else {
                    if (data) m_freem(data);
                    lost|=1U<<(event.group-1);
                }
            }
            if (rd_route_subscribed(endpoint,lost)) {
                struct socket *so=endpoint->owner->socket;
                socket_lock(so,1);
                so->so_error=ENOBUFS;
                sorwakeup(so);
                socket_unlock(so,1);
            }
        }
        lck_mtx_unlock(&rd_uevent_lock);
    }
    lck_mtx_unlock(&rd_route_delivery_lock);
}

static void
rd_route_deliver(thread_call_param_t arg0 __unused, thread_call_param_t arg1 __unused)
{
    rd_route_flush_events();
}

static int
rd_route_events_init(void)
{
    lck_mtx_lock(&rd_uevent_lock);
    thread_call_t worker=rd_route_worker;
    if (!worker) {
        worker=thread_call_allocate_with_options(rd_route_deliver,NULL,
            THREAD_CALL_PRIORITY_KERNEL,THREAD_CALL_OPTIONS_ONCE);
        os_atomic_store(&rd_route_worker,worker,release);
    }
    lck_mtx_unlock(&rd_uevent_lock);
    return worker?0:ENOMEM;
}

bool
rd_linux_rtnl_watching(void)
{
    return os_atomic_load(&rd_route_ports,relaxed)!=0;
}

static void
rd_route_post(const struct rd_route_event *event)
{
    thread_call_t worker=os_atomic_load(&rd_route_worker,acquire);
    if (!worker) return;
    lck_spin_lock(&rd_route_event_lock);
    if (rd_route_count==RD_ROUTE_EVENT_LIMIT) {
        rd_route_overflow|=1U<<(event->group-1);
    } else {
        unsigned next=(rd_route_first+rd_route_count)%RD_ROUTE_EVENT_LIMIT;
        rd_route_events[next]=*event;
        rd_route_count++;
    }
    lck_spin_unlock(&rd_route_event_lock);
    thread_call_enter(worker);
}

void
rd_linux_rtnl_link(ifnet_t interface, bool removed)
{
    if (!rd_linux_rtnl_watching()) return;
    struct rd_route_event event={
        .link=rd_route_link_info(interface),.mtu=ifnet_mtu(interface),
        .group=RD_ROUTE_LINK_GROUP,.message=removed?17:16,
    };
    if (event.link.index && !rd_linux_ifname(interface,event.name)) rd_route_post(&event);
}

void
rd_linux_rtnl_address(ifnet_t interface, bool removed, const struct sockaddr *local,
    const struct sockaddr *mask, const struct sockaddr *peer)
{
    if (!local || !mask || (local->sa_family!=AF_INET && local->sa_family!=AF_INET6)) return;
    struct rd_route_event event={
        .link.index=ifnet_index(interface),.interface_flags=ifnet_flags(interface),
        .group=local->sa_family==AF_INET?RD_ROUTE_IPV4_ADDR_GROUP:RD_ROUTE_IPV6_ADDR_GROUP,
        .message=removed?21:20,
    };
    if (!event.link.index || rd_linux_ifname(interface,event.name)) return;
    memcpy(&event.local,local,MIN(local->sa_len,sizeof(event.local)));
    memcpy(&event.mask,mask,MIN(mask->sa_len,sizeof(event.mask)));
    if (peer) memcpy(&event.peer,peer,MIN(peer->sa_len,sizeof(event.peer)));
    rd_route_post(&event);
}

void rd_linux_rtnl_route(uint32_t, int, int, const struct sockaddr *,
    const struct sockaddr *, const struct sockaddr *, const struct rd_ipv4_route_metadata *);

void
rd_linux_rtnl_route(uint32_t index, int operation, int flags, const struct sockaddr *dst,
    const struct sockaddr *mask, const struct sockaddr *gateway,
    const struct rd_ipv4_route_metadata *metadata)
{
    if (!rd_linux_rtnl_watching() || !rd_route_exportable(flags,gateway,metadata) || !index || !dst ||
        (dst->sa_family!=AF_INET && dst->sa_family!=AF_INET6)) return;
    struct rd_route_event event={
        .link.index=index,.route_flags=flags,
        .group=dst->sa_family==AF_INET?RD_ROUTE_IPV4_ROUTE_GROUP:RD_ROUTE_IPV6_ROUTE_GROUP,
        .message=operation==RTM_DELETE?RD_RTM_DELROUTE:RD_RTM_NEWROUTE,
    };
    if (metadata) {
        event.has_route_metadata=true;
        event.route_metadata=*metadata;
    }
    memcpy(&event.local,dst,MIN(dst->sa_len,sizeof(event.local)));
    if (mask) memcpy(&event.mask,mask,MIN(mask->sa_len,sizeof(event.mask)));
    /* Link-layer gateway addresses are not part of Linux route messages. */
    if (gateway && gateway->sa_family==dst->sa_family)
        memcpy(&event.peer,gateway,MIN(gateway->sa_len,sizeof(event.peer)));
    rd_route_post(&event);
}
