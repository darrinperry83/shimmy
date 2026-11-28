/* Read-only rtnetlink dumps from XNU's live ifnet and ifaddr tables.
 * Related wire contracts also exist in src/netlink_route_snapshot.c. */
#include <net/if.h>
#include <net/if_types.h>
#include <net/kpi_interface.h>
#include <sys/kpi_mbuf.h>
#include <netinet6/scope6_var.h>

struct rd_route_header { uint32_t length; uint16_t type, flags; uint32_t sequence, port; };
struct rd_route_link { uint8_t family, pad; uint16_t type; uint32_t index, flags, change; };
struct rd_route_addr { uint8_t family, prefix, flags, scope; uint32_t index; };
struct rd_route_attribute { uint16_t length, type; };
_Static_assert(sizeof(struct rd_route_header)==16 && sizeof(struct rd_route_link)==16 &&
    sizeof(struct rd_route_addr)==8 && sizeof(struct rd_route_attribute)==4,"Linux rtnetlink layout");

enum { RD_ROUTE_REQUEST_MAX=152, RD_ROUTE_RESPONSE_MAX=8192, RD_ROUTE_MULTI=2 };
struct rd_route_dump {
    uint8_t *bytes;
    size_t used;
    uint32_t sequence, port;
    int error;
};

static void
rd_route_put(struct rd_route_dump *dump, const void *data, size_t length)
{
    size_t padded = (length + 3) & ~3UL;
    if (dump->error) return;
    if (padded > RD_ROUTE_RESPONSE_MAX - dump->used) {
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

static void
rd_route_header(struct rd_route_dump *dump, size_t base, uint16_t message)
{
    if (dump->error) return;
    struct rd_route_header header = {(uint32_t)(dump->used - base), message,
        RD_ROUTE_MULTI, dump->sequence, dump->port};
    memcpy(dump->bytes + base, &header, sizeof(header));
}

static int
rd_route_ifname(ifnet_t interface, char name[IFNAMSIZ])
{
    const char *base = ifnet_name(interface);
    if (!base) return ENODEV;
    int length = snprintf(name, IFNAMSIZ, "%s%u", base, ifnet_unit(interface));
    return length > 0 && length < IFNAMSIZ ? 0 : ENAMETOOLONG;
}

static void
rd_route_link_message(struct rd_route_dump *dump, ifnet_t interface, const char *name)
{
    uint16_t flags = ifnet_flags(interface);
    uint16_t type = ifnet_type(interface);
    struct rd_route_link link = {.index=ifnet_index(interface),.type=65534};
    if (type == IFT_ETHER) link.type=1;
    else if (type == IFT_LOOP) link.type=772;
    if (flags & IFF_UP) link.flags|=0x1;
    if (flags & IFF_BROADCAST) link.flags|=0x2;
    if (flags & IFF_LOOPBACK) link.flags|=0x8;
    if (flags & IFF_POINTOPOINT) link.flags|=0x10;
    if (flags & IFF_RUNNING) link.flags|=0x40;
    if (flags & IFF_NOARP) link.flags|=0x80;
    if (flags & IFF_PROMISC) link.flags|=0x100;
    if (flags & IFF_MULTICAST) link.flags|=0x1000;

    size_t base = dump->used;
    rd_route_put(dump,NULL,sizeof(struct rd_route_header));
    rd_route_put(dump,&link,sizeof(link));
    rd_route_attr(dump,3,name,(uint16_t)(strlen(name)+1));
    uint32_t mtu = ifnet_mtu(interface);
    if (mtu) rd_route_attr(dump,4,&mtu,sizeof(mtu));
    uint8_t address[32], length=ifnet_addrlen(interface);
    if (length && length<=sizeof(address) && !ifnet_lladdr_copy_bytes(interface,address,length)) {
        rd_route_attr(dump,1,address,length);
    }
    rd_route_header(dump,base,16);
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
rd_route_addr_message(struct rd_route_dump *dump, ifnet_t interface, ifaddr_t addr, const char *name)
{
    sa_family_t family = ifaddr_address_family(addr);
    size_t length = family == AF_INET ? 4 : 16;
    struct sockaddr_storage local={}, mask={}, peer={};
    int error=ifaddr_address(addr,(struct sockaddr *)&local,sizeof(local));
    if (!error) error=ifaddr_netmask(addr,(struct sockaddr *)&mask,sizeof(mask));
    if (error) return error;

    uint8_t address[16]={}, netmask[16]={}, destination[16]={};
    rd_route_address_bytes(&local,family,address);
    if (family == AF_INET) memcpy(netmask,&((struct sockaddr_in *)&mask)->sin_addr,4);
    else memcpy(netmask,&((struct sockaddr_in6 *)&mask)->sin6_addr,16);
    memcpy(destination,address,length);
    uint16_t flags=ifnet_flags(interface);
    if ((flags & IFF_POINTOPOINT) && !ifaddr_dstaddress(addr,(struct sockaddr *)&peer,sizeof(peer)) && peer.ss_family==family) {
        rd_route_address_bytes(&peer,family,destination);
    }
    struct rd_route_addr info={.family=(uint8_t)rd_sock_linux_family(family),.index=ifnet_index(interface)};
    bool zero=false;
    for (size_t i=0;i<length;i++) for (unsigned bit=0x80;bit;bit>>=1) {
        if (!(netmask[i] & bit)) zero=true;
        else if (zero) return EINVAL;
        else info.prefix++;
    }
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
    if (family==AF_INET) rd_route_attr(dump,3,name,(uint16_t)(strlen(name)+1));
    uint32_t address_flags=info.flags;
    rd_route_attr(dump,8,&address_flags,sizeof(address_flags));
    rd_route_header(dump,base,20);
    return dump->error;
}

static int
rd_route_snapshot(struct rd_route_dump *dump, bool links, uint8_t family)
{
    ifnet_t *interfaces=NULL;
    uint32_t count=0;
    int error=ifnet_list_get(IFNET_FAMILY_ANY,&interfaces,&count);
    if (error) return error;
    for (uint32_t i=0; i<count && !dump->error; i++) {
        ifnet_t interface=interfaces[i];
        char name[IFNAMSIZ];
        if ((error=rd_route_ifname(interface,name))) break;
        if (links) {
            rd_route_link_message(dump,interface,name);
            continue;
        }
        ifaddr_t *addresses=NULL;
        unsigned address_count=0;
        error=ifnet_get_address_list_with_count(interface,&addresses,&address_count);
        if (error) break;
        for (unsigned j=0;j<address_count;j++) {
            sa_family_t native=ifaddr_address_family(addresses[j]);
            if ((native!=AF_INET && native!=AF_INET6) || (family && family!=rd_sock_linux_family(native))) continue;
            if ((error=rd_route_addr_message(dump,interface,addresses[j],name))) break;
        }
        ifnet_free_address_list(addresses);
        if (error) break;
    }
    ifnet_list_free(interfaces);
    if (error) return error;
    size_t base=dump->used;
    rd_route_put(dump,NULL,sizeof(struct rd_route_header)+sizeof(int32_t));
    rd_route_header(dump,base,3);
    return dump->error;
}

static int
rd_route_parse_request(const uint8_t *bytes, size_t length, bool *links, uint8_t *family,
    uint32_t *sequence)
{
    struct rd_route_header header;
    memcpy(&header,bytes,sizeof(header));
    if (header.length<sizeof(header) || header.length>length) return EINVAL;
    /* iproute2 sends a zeroed attribute area after its address dump message. */
    for (size_t i=header.length;i<length;i++) {
        if (bytes[i]) return EINVAL;
    }
    length=header.length;
    if (header.flags!=0x301 && header.flags!=0x305) return ENOTSUP;
    *links=header.type==18;
    if (!*links && header.type!=22) return ENOTSUP;
    size_t fields=*links?sizeof(struct rd_route_link):sizeof(struct rd_route_addr);
    if (length<sizeof(header)+fields) return EINVAL;
    *family=bytes[sizeof(header)];
    if (*family!=0 && *family!=2 && *family!=10 && !(*links && *family==17)) return ENOTSUP;
    *sequence=header.sequence;
    const uint8_t zeros[sizeof(struct rd_route_link)]={};
    if (memcmp(bytes+sizeof(header)+1,zeros,fields-1)) return ENOTSUP;
    size_t basic=sizeof(header)+fields;
    if (length==basic) return 0;
    if (!*links || length!=basic+8) return ENOTSUP;
    struct rd_route_attribute attr;
    uint32_t mask;
    memcpy(&attr,bytes+basic,sizeof(attr));
    memcpy(&mask,bytes+basic+sizeof(attr),sizeof(mask));
    /* iproute2 requests VF metadata and may ask to omit statistics. Neither
     * appears in this read-only snapshot. */
    return attr.type==29 && attr.length==8 && !(mask&~9U) ? 0 : ENOTSUP;
}

/* The caller holds the Linux fileproc across send, pinning this endpoint. */
static struct rd_uevent *
rd_netlink_route_endpoint(struct socket *so)
{
    lck_spin_lock(&rd_sock_lock);
    struct rd_sock *owner=rd_sock_find_locked(so);
    struct rd_uevent *endpoint=owner?owner->uevent:NULL;
    if (endpoint && endpoint->protocol!=RD_NETLINK_ROUTE) endpoint=NULL;
    lck_spin_unlock(&rd_sock_lock);
    return endpoint;
}

static int
rd_netlink_route_send(proc_t p, struct rd_uevent *endpoint, uio_t uio,
    const struct rd_sock_msg *msg, uint64_t address_length, int64_t *result)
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
    if (length<24 || length>RD_ROUTE_REQUEST_MAX) return EINVAL;
    uint8_t request[RD_ROUTE_REQUEST_MAX];
    int error=uiomove(request,(int)length,uio);
    if (error) return error;
    bool links;
    uint8_t family;
    uint32_t sequence;
    error=rd_route_parse_request(request,(size_t)length,&links,&family,&sequence);
    if (error) return error;
    struct rd_netlink_address local={.family=RD_AF_NETLINK};
    error=rd_uevent_bind_address(p,endpoint,&local,true);
    if (error) return error;

    struct rd_route_dump dump={.sequence=sequence,.port=local.port};
    dump.bytes=kalloc_data(RD_ROUTE_RESPONSE_MAX,Z_WAITOK|Z_ZERO);
    if (!dump.bytes) return ENOMEM;
    error=rd_route_snapshot(&dump,links,family);
    struct mbuf *data=NULL;
    if (!error) {
        data=m_gethdr(M_WAIT,MT_DATA);
        error=data?mbuf_copyback(data,0,dump.used,dump.bytes,MBUF_WAITOK):ENOBUFS;
    }
    kfree_data(dump.bytes,RD_ROUTE_RESPONSE_MAX);
    if (error) {
        if (data) m_freem(data);
        return error;
    }

    struct rd_sock *owner=endpoint->owner;
    struct socket *so=owner->socket;
    struct sockaddr source={.sa_len=2,.sa_family=AF_UNIX};
    socket_lock(so,1);
    lck_spin_lock(&rd_sock_lock);
    bool credentials=owner->passcred;
    lck_spin_unlock(&rd_sock_lock);
    struct rd_sock_cred root={};
    struct mbuf *control=credentials?sbcreatecontrol((caddr_t)&root,sizeof(root),SCM_CREDS,SOL_SOCKET):NULL;
    if (credentials&&!control) {
        m_freem(data);
        error=ENOBUFS;
    } else if (sbappendaddr(&so->so_rcv,&source,data,control,&error)) {
        sorwakeup(so);
        *result=length;
    } else {
        if (control) m_freem(control);
        if (!error) error=ENOBUFS;
    }
    socket_unlock(so,1);
    return error;
}
