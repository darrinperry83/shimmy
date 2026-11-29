/* AF_PACKET over native Ethernet interfaces owned by a Linux domain. */
#include <net/ethernet.h>

enum { RD_SOL_PACKET=263, RD_PACKET_AUXDATA=8, RD_ETH_ALL=3,
    RD_PACKET_ADD_MEMBERSHIP=1, RD_PACKET_DROP_MEMBERSHIP=2, RD_PACKET_MEMBER_LIMIT=16,
    RD_PACKET_HOST=0, RD_PACKET_BROADCAST=1, RD_PACKET_MULTICAST=2,
    RD_PACKET_LIMIT=65535, RD_PACKET_BUCKETS=64 };
struct rd_packet_address {
    uint16_t family, protocol;
    int32_t index;
    uint16_t hardware;
    uint8_t kind, length, address[8];
};
_Static_assert(sizeof(struct rd_packet_address)==20,"Linux sockaddr_ll");

struct rd_packet {
    LIST_ENTRY(rd_packet) link;
    struct rd_sock *owner;
    ifnet_t interface;
    uint64_t generation;
    uint32_t index;
    uint16_t protocol;
    uint8_t type, priority;
    bool auxdata;
    struct bpf_insn *filter;
    unsigned filter_count;
    lck_mtx_t memberships_lock;
    struct rd_packet_member {
        ifmultiaddr_t native;
        uint32_t references;
        uint8_t address[ETHER_ADDR_LEN];
    } memberships[RD_PACKET_MEMBER_LIMIT];
};
static LCK_MTX_DECLARE(rd_packet_lock,&rd_sock_group);
static LIST_HEAD(,rd_packet) rd_packet_receivers[RD_PACKET_BUCKETS];
uint32_t rd_linux_packet_count;
static const uint8_t rd_packet_broadcast[ETHER_ADDR_LEN]={255,255,255,255,255,255};

static unsigned
rd_packet_bucket(ifnet_t interface)
{
    return ((uintptr_t)interface>>5)&(RD_PACKET_BUCKETS-1);
}

void rd_linux_packet_input(ifnet_t,uint64_t,struct mbuf *,const char *);
int rd_linux_if_packet_output(ifnet_t,uint64_t,struct mbuf *);
int rd_linux_if_packet_membership(ifnet_t,uint64_t,const struct sockaddr *,ifmultiaddr_t *);

static struct rd_packet *
rd_packet_endpoint(struct socket *so)
{
    lck_spin_lock(&rd_sock_lock);
    struct rd_sock *sock=rd_sock_find_locked(so);
    struct rd_packet *packet=sock?sock->packet:NULL;
    lck_spin_unlock(&rd_sock_lock);
    return packet;
}

static bool
rd_packet_ethernet(ifnet_t interface)
{
    uint8_t type=ifnet_type(interface);
    return (type==IFT_ETHER || type==IFT_BRIDGE) && ifnet_hdrlen(interface)==ETHER_HDR_LEN;
}

static int
rd_packet_create(proc_t p,uint32_t type,uint64_t protocol,int *result)
{
    if (protocol>UINT16_MAX || (type&~0x8080fU)) return EINVAL;
    if ((type&15)!=2 && (type&15)!=3) return ESOCKTNOSUPPORT;
    if (!rd_linux_cap_authorize(kauth_cred_get(),RDXNU_CAP_NET_RAW)) return EPERM;
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    uint64_t generation=0;
    ifnet_t interface=rd_linux_domain_network_interface(domain,&generation);
    if (interface) ifnet_reference(interface);
    rd_linux_domain_release(domain);
    if (!interface) return EPERM;
    if (!rd_packet_ethernet(interface)) {
        ifnet_release(interface);
        return EAFNOSUPPORT;
    }
    struct fileproc *fp=NULL;
    struct rd_sock *owner=NULL;
    int fd=-1;
    int error=rd_sock_prepare(p,1,(type&~15U)|2,0,&fp,&fd,&owner);
    if (error) {
        ifnet_release(interface);
        return error;
    }
    struct rd_packet *packet=kalloc_type(struct rd_packet,Z_WAITOK|Z_ZERO);
    if (!packet) {
        rd_sock_abort(p,fp,fd,owner);
        ifnet_release(interface);
        return ENOMEM;
    }
    packet->owner=owner;
    packet->interface=interface;
    packet->generation=generation;
    packet->index=ifnet_index(interface);
    packet->type=type&15;
    packet->protocol=(uint16_t)protocol;
    lck_mtx_init(&packet->memberships_lock,&rd_sock_group,LCK_ATTR_NULL);
    owner->packet=packet;
    rd_sock_register(owner);
    lck_mtx_lock(&rd_packet_lock);
    LIST_INSERT_HEAD(&rd_packet_receivers[rd_packet_bucket(interface)],packet,link);
    os_atomic_inc(&rd_linux_packet_count,relaxed);
    lck_mtx_unlock(&rd_packet_lock);
    proc_fdlock(p);
    procfdtbl_releasefd(p,fd,NULL);
    fp_drop(p,fd,fp,1);
    proc_fdunlock(p);
    *result=fd;
    return 0;
}

static void
rd_packet_close(struct rd_packet *packet)
{
    lck_mtx_lock(&rd_packet_lock);
    LIST_REMOVE(packet,link);
    os_atomic_dec(&rd_linux_packet_count,relaxed);
    lck_mtx_unlock(&rd_packet_lock);
    if (packet->filter) kfree_data(packet->filter,packet->filter_count*sizeof(*packet->filter));
    for (unsigned i=0;i<RD_PACKET_MEMBER_LIMIT;i++) {
        ifmultiaddr_t member=packet->memberships[i].native;
        if (member) {
            ifnet_remove_multicast(member);
            ifmaddr_release(member);
        }
    }
    lck_mtx_destroy(&packet->memberships_lock,&rd_sock_group);
    ifnet_release(packet->interface);
    kfree_type(struct rd_packet,packet);
}

static int
rd_packet_copy_address(const struct rd_packet_address *address,user_addr_t out,user_addr_t len)
{
    int32_t capacity;
    if (copyin(len,&capacity,sizeof(capacity))) return EFAULT;
    if (capacity<0) return EINVAL;
    int32_t size=sizeof(*address);
    size_t copied=(size_t)MIN(capacity,size);
    if (copied && copyout(address,out,copied)) return EFAULT;
    return copyout(&size,len,sizeof(size));
}

static int
rd_packet_receive_name(struct sockaddr *source,user_addr_t out,user_addr_t len)
{
    struct rd_packet_address address;
    if (!source || source->sa_len!=sizeof(address)+2) return EIO;
    memcpy(&address,(const uint8_t *)source+2,sizeof(address));
    return rd_packet_copy_address(&address,out,len);
}

static int
rd_packet_read_address(const struct rd_packet *packet,user_addr_t address,uint64_t length,
    struct rd_packet_address *value)
{
    if (length<sizeof(*value)) return EINVAL;
    if (copyin(address,value,sizeof(*value))) return EFAULT;
    if (value->family!=RD_AF_PACKET) return EAFNOSUPPORT;
    return value->index && (uint32_t)value->index!=packet->index?EPERM:0;
}

static int
rd_packet_set_filter(struct rd_packet *packet,const uint64_t a[6])
{
    struct bpf_insn *filter=NULL;
    unsigned count=0;
    if (a[2]==RD_SO_ATTACH_FILTER) {
        int error=rd_load_socket_filter(a[3],a[4],&filter,&count);
        if (error) return error;
    }
    lck_mtx_lock(&rd_packet_lock);
    struct bpf_insn *old=packet->filter;
    unsigned old_count=packet->filter_count;
    packet->filter=filter;
    packet->filter_count=count;
    lck_mtx_unlock(&rd_packet_lock);
    if (!old && !filter) return ENOENT;
    if (old) kfree_data(old,old_count*sizeof(*old));
    return 0;
}

static int
rd_packet_option(struct rd_packet *packet,bool set,const uint64_t a[6])
{
    bool aux=a[1]==RD_SOL_PACKET && a[2]==RD_PACKET_AUXDATA;
    bool priority=a[1]==1 && a[2]==12;
    bool device=a[1]==1 && a[2]==RD_SO_BINDTOIFINDEX;
    if (!set) {
        lck_mtx_lock(&rd_packet_lock);
        uint32_t value=aux?packet->auxdata:priority?packet->priority:device?packet->index:
            a[2]==3?packet->type:a[2]==38?packet->protocol:RD_AF_PACKET;
        lck_mtx_unlock(&rd_packet_lock);
        return rd_uevent_copy_option(value,a);
    }
    if (a[4]<sizeof(uint32_t)) return EINVAL;
    uint32_t value;
    if (copyin(a[3],&value,sizeof(value))) return EFAULT;
    if (device) return value && value!=packet->index?EPERM:0;
    if (priority && value>15) return EINVAL;
    lck_mtx_lock(&rd_packet_lock);
    if (aux) packet->auxdata=value!=0;
    else packet->priority=(uint8_t)value;
    lck_mtx_unlock(&rd_packet_lock);
    return 0;
}

static bool
rd_packet_membership_option(uint64_t option)
{
    return option==RD_PACKET_ADD_MEMBERSHIP || option==RD_PACKET_DROP_MEMBERSHIP;
}

static int
rd_packet_membership(struct rd_packet *packet,const uint64_t a[6])
{
    struct { int32_t index; uint16_t type,length; uint8_t address[8]; } request;
    if (a[4]<sizeof(request)) return EINVAL;
    if (copyin(a[3],&request,sizeof(request))) return EFAULT;
    if ((uint32_t)request.index!=packet->index) return EPERM;
    if (request.type!=0 || request.length!=ETHER_ADDR_LEN || !(request.address[0]&1))
        return EINVAL;

    lck_mtx_lock(&packet->memberships_lock);
    struct rd_packet_member *member=NULL,*free_slot=NULL;
    for (unsigned i=0;i<RD_PACKET_MEMBER_LIMIT;i++) {
        struct rd_packet_member *entry=&packet->memberships[i];
        if (!entry->native) {
            if (!free_slot) free_slot=entry;
        } else if (!memcmp(entry->address,request.address,ETHER_ADDR_LEN)) {
            member=entry;
            break;
        }
    }
    int error=0;
    if (a[2]==RD_PACKET_DROP_MEMBERSHIP) {
        if (!member) error=EADDRNOTAVAIL;
        else if (--member->references==0) {
            error=ifnet_remove_multicast(member->native);
            if (error && error!=ENXIO) member->references=1;
            else {
                ifmaddr_release(member->native);
                member->native=NULL;
                error=0;
            }
        }
    } else if (member) {
        if (member->references==UINT32_MAX) error=ENOBUFS;
        else member->references++;
    } else if (!free_slot) {
        error=ENOBUFS;
    } else {
        struct sockaddr_dl address={.sdl_len=sizeof(address),.sdl_family=AF_LINK,
            .sdl_index=(uint16_t)packet->index,.sdl_alen=ETHER_ADDR_LEN};
        memcpy(address.sdl_data,request.address,ETHER_ADDR_LEN);
        error=rd_linux_if_packet_membership(packet->interface,packet->generation,
            (const struct sockaddr *)&address,&free_slot->native);
        if (!error) {
            free_slot->references=1;
            memcpy(free_slot->address,request.address,ETHER_ADDR_LEN);
        }
    }
    lck_mtx_unlock(&packet->memberships_lock);
    return error;
}

static bool
rd_packet_call(proc_t p,struct rd_packet *packet,uint64_t nr,const uint64_t a[6],int *error)
{
    if (rd_linux_domain_id(p)!=packet->owner->domain) {
        *error=EPERM;
    } else if (nr==200) {
        struct rd_packet_address address;
        *error=rd_packet_read_address(packet,a[1],a[2],&address);
        if (!*error) {
            lck_mtx_lock(&rd_packet_lock);
            packet->protocol=address.protocol;
            lck_mtx_unlock(&rd_packet_lock);
        }
    } else if (nr==204) {
        lck_mtx_lock(&rd_packet_lock);
        struct rd_packet_address address={.family=RD_AF_PACKET,.protocol=packet->protocol,
            .index=(int32_t)packet->index,.hardware=1};
        lck_mtx_unlock(&rd_packet_lock);
        *error=rd_packet_copy_address(&address,a[1],a[2]);
    } else if (nr==205) {
        *error=ENOTCONN;
    } else if (nr==201 || nr==202 || nr==203 || nr==242) {
        *error=ENOTSUP;
    } else if (nr==208 && a[1]==1 && (a[2]==RD_SO_ATTACH_FILTER || a[2]==RD_SO_DETACH_FILTER)) {
        *error=rd_packet_set_filter(packet,a);
    } else if (nr==208 && a[1]==RD_SOL_PACKET && rd_packet_membership_option(a[2])) {
        *error=rd_packet_membership(packet,a);
    } else if ((nr==208 || nr==209) && ((a[1]==RD_SOL_PACKET && a[2]==RD_PACKET_AUXDATA) ||
        (a[1]==1 && (a[2]==12 || a[2]==RD_SO_BINDTOIFINDEX ||
        (nr==209 && (a[2]==3 || a[2]==38 || a[2]==39)))))) {
        *error=rd_packet_option(packet,nr==208,a);
    } else {
        return false;
    }
    return true;
}

static int
rd_packet_send(proc_t p,struct rd_packet *packet,uio_t uio,const struct rd_sock_msg *msg,
    uint64_t address_length,int64_t *result)
{
    if (rd_linux_domain_id(p)!=packet->owner->domain) return EPERM;
    if (msg->controllen) return ENOTSUP;
    if (!msg->name) return EDESTADDRREQ;
    struct rd_packet_address address;
    int error=rd_packet_read_address(packet,msg->name,address_length,&address);
    if (error) return error;
    bool cooked=packet->type==2;
    size_t length=(size_t)uio_resid(uio);
    if (cooked && (address.length!=ETHER_ADDR_LEN || !address.protocol)) return EINVAL;
    if (!cooked && length<ETHER_HDR_LEN) return EINVAL;
    size_t bytes=length+(cooked?ETHER_HDR_LEN:0);
    if (bytes>RD_PACKET_LIMIT || bytes>ifnet_mtu(packet->interface)+ETHER_HDR_LEN) return EMSGSIZE;
    uint8_t *frame=kalloc_data(bytes,Z_WAITOK);
    if (!frame) return ENOMEM;
    if (cooked) {
        struct ether_header header={.ether_type=address.protocol};
        memcpy(header.ether_dhost,address.address,ETHER_ADDR_LEN);
        error=ifnet_lladdr_copy_bytes(packet->interface,header.ether_shost,ETHER_ADDR_LEN);
        memcpy(frame,&header,sizeof(header));
    }
    if (!error) error=uiomove(frame+(cooked?ETHER_HDR_LEN:0),(int)length,uio);
    struct mbuf *data=NULL;
    if (!error) {
        data=m_gethdr(M_WAIT,MT_DATA);
        error=data?mbuf_copyback(data,0,bytes,frame,MBUF_WAITOK):ENOBUFS;
    }
    if (!error) {
        mbuf_pkthdr_setlen(data,bytes);
        if (!memcmp(frame,rd_packet_broadcast,ETHER_ADDR_LEN)) data->m_flags|=M_BCAST;
        else if (frame[0]&1) data->m_flags|=M_MCAST;
        lck_mtx_lock(&rd_packet_lock);
        uint8_t priority=packet->priority;
        lck_mtx_unlock(&rd_packet_lock);
        if (priority>=6) mbuf_set_service_class(data,MBUF_SC_VO);
        else if (priority>=4) mbuf_set_service_class(data,MBUF_SC_VI);
        else if (priority==1 || priority==2) mbuf_set_service_class(data,MBUF_SC_BK);
    }
    kfree_data(frame,bytes);
    if (error) {
        if (data) m_freem(data);
        return error;
    }
    error=rd_linux_if_packet_output(packet->interface,packet->generation,data);
    if (!error) *result=(int64_t)length;
    return error;
}

void
rd_linux_packet_input(ifnet_t interface,uint64_t generation,struct mbuf *payload,const char *frame)
{
    if (!rd_packet_ethernet(interface)) return;
    struct ether_header header;
    memcpy(&header,frame,sizeof(header));
    uint8_t kind=!memcmp(header.ether_dhost,rd_packet_broadcast,ETHER_ADDR_LEN)?RD_PACKET_BROADCAST:
        (header.ether_dhost[0]&1)?RD_PACKET_MULTICAST:RD_PACKET_HOST;
    size_t network_length=mbuf_pkthdr_len(payload);
    if (network_length>RD_PACKET_LIMIT-ETHER_HDR_LEN) return;

    lck_mtx_lock(&rd_packet_lock);
    struct rd_packet *packet;
    LIST_FOREACH(packet,&rd_packet_receivers[rd_packet_bucket(interface)],link) {
        if (packet->interface!=interface || packet->generation!=generation || !packet->protocol ||
            (packet->protocol!=header.ether_type && packet->protocol!=htons(RD_ETH_ALL))) continue;
        struct mbuf *data=m_dup(payload,M_DONTWAIT);
        if (!data) continue;
        mbuf_pkthdr_setrcvif(data,NULL);
        size_t prefix=packet->type==3?sizeof(header):0;
        size_t original=network_length+prefix;
        if (prefix) {
            data=m_prepend(data,(int)prefix,M_DONTWAIT);
            if (!data) continue;
            memcpy(mtod(data,void *),&header,prefix);
            mbuf_pkthdr_setlen(data,original);
        }
        size_t captured=original;
        if (packet->filter) {
            struct bpf_packet bpf={.bpfp_type=BPF_PACKET_TYPE_MBUF,.bpfp_mbuf=data,.bpfp_total_length=original};
            captured=MIN(original,bpf_filter(packet->filter,packet->filter_count,
                (u_char *)&bpf,(unsigned)original,0));
            if (!captured) {
                m_freem(data);
                continue;
            }
            if (captured<original) m_adj(data,(int)captured-(int)original);
        }
        struct rd_packet_address address={.family=RD_AF_PACKET,.protocol=header.ether_type,
            .index=(int32_t)packet->index,.hardware=1,.kind=kind,.length=ETHER_ADDR_LEN};
        memcpy(address.address,header.ether_shost,ETHER_ADDR_LEN);
        struct { uint8_t length,family,bytes[sizeof(address)]; } source={sizeof(source),AF_UNIX,{}};
        memcpy(source.bytes,&address,sizeof(address));

        struct socket *so=packet->owner->socket;
        struct mbuf *control=NULL, *time_control=NULL;
        if (packet->auxdata) {
            struct rd_packet_aux aux={.status=1,.length=(uint32_t)original,.snaplen=(uint32_t)captured,
                .net=(uint16_t)prefix};
            control=sbcreatecontrol((caddr_t)&aux,sizeof(aux),RD_SCM_PACKET_AUX,SOL_SOCKET);
            if (!control) {
                m_freem(data);
                continue;
            }
        }
        lck_spin_lock(&rd_sock_lock);
        bool timestamp=packet->owner->timestamp!=0;
        lck_spin_unlock(&rd_sock_lock);
        if (timestamp) {
            struct timespec now;
            nanotime(&now);
            time_control=sbcreatecontrol((caddr_t)&now,sizeof(now),RD_SCM_PACKET_TIME,SOL_SOCKET);
            if (time_control) {
                time_control->m_next=control;
                control=time_control;
            }
        }
        socket_lock(so,1);
        int error=0;
        if (sbappendaddr(&so->so_rcv,(struct sockaddr *)&source,data,control,&error)) sorwakeup(so);
        else if (control) m_freem(control);
        socket_unlock(so,1);
    }
    lck_mtx_unlock(&rd_packet_lock);
}
