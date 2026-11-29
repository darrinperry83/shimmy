/* Linux IPv4 configuration requests. Native ifaddr and route objects own state. */
enum { RD_IPV4_DELETE=0, RD_IPV4_CREATE=1, RD_IPV4_REPLACE=2, RD_IPV4_UPSERT=3 };
enum { RD_NL_REPLACE=0x100, RD_NL_EXCL=0x200, RD_NL_CREATE=0x400, RD_NL_APPEND=0x800 };
enum { RD_IFA_ADDRESS=1, RD_IFA_LOCAL=2, RD_IFA_LABEL=3, RD_IFA_BROADCAST=4,
    RD_IFA_CACHEINFO=6, RD_IFA_FLAGS=8, RD_IFA_RT_PRIORITY=9, RD_IFA_PROTO=11 };
enum { RD_IFA_PERMANENT=0x80, RD_IFA_NOPREFIXROUTE=0x200 };
enum { RD_RTA_PREF=20, RD_RTA_EXPIRES=23 };

int rd_linux_if_ipv4_address(ifnet_t,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);
int rd_linux_if_ipv4_route(ifnet_t,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,
    const struct rd_ipv4_route_metadata *,uint32_t);

static int
rd_ipv4_operation(const struct rd_route_header *header,uint32_t *operation)
{
    uint16_t flags=header->flags;
    if (!(flags&RD_NL_REQUEST)) return EINVAL;
    flags&=~(RD_NL_REQUEST|RD_NL_ACK);
    if (header->type==RD_RTM_DELADDR || header->type==RD_RTM_DELROUTE) {
        if (flags) return ENOTSUP;
        *operation=RD_IPV4_DELETE;
    } else if (header->type==RD_RTM_NEWADDR) {
        /* IPv4 address insertion does not require CREATE on Linux. */
        if (flags&~(RD_NL_REPLACE|RD_NL_EXCL|RD_NL_CREATE)) return ENOTSUP;
        *operation=(flags&RD_NL_REPLACE) && !(flags&RD_NL_EXCL)?RD_IPV4_UPSERT:RD_IPV4_CREATE;
    } else if (flags==RD_NL_CREATE || flags==(RD_NL_CREATE|RD_NL_EXCL) ||
        flags==(RD_NL_CREATE|RD_NL_APPEND)) {
        *operation=RD_IPV4_CREATE;
    } else if (flags==RD_NL_REPLACE) {
        *operation=RD_IPV4_REPLACE;
    } else if (flags==(RD_NL_CREATE|RD_NL_REPLACE)) {
        *operation=RD_IPV4_UPSERT;
    } else {
        return ENOTSUP;
    }
    return 0;
}

static const uint8_t *
rd_ipv4_attr(const uint8_t **bytes,size_t *length,struct rd_route_attribute *attribute)
{
    if (*length<sizeof(*attribute)) return NULL;
    memcpy(attribute,*bytes,sizeof(*attribute));
    size_t padded=(attribute->length+3U)&~3U;
    if (attribute->length<sizeof(*attribute) || padded>*length) return NULL;
    const uint8_t *payload=*bytes+sizeof(*attribute);
    *bytes+=padded;
    *length-=padded;
    return payload;
}

static uint32_t
rd_ipv4_mask(uint8_t prefix)
{
    return prefix?htonl(UINT32_MAX<<(32-prefix)):0;
}

static int
rd_route_ipv4_address(ifnet_t interface,uint64_t generation,const struct rd_route_header *header,
    const uint8_t *request)
{
    uint32_t operation;
    int error=rd_ipv4_operation(header,&operation);
    if (error) return error;
    struct rd_route_addr message;
    size_t fixed=sizeof(*header)+sizeof(message);
    if (header->length<fixed) return EINVAL;
    memcpy(&message,request+sizeof(*header),sizeof(message));
    if (message.family!=AF_INET || message.scope!=0) return ENOTSUP;
    if (!message.index || !message.prefix || message.prefix>32) return EINVAL;

    uint32_t local=0,address=0,broadcast=0,flags=message.flags,seen=0;
    const uint8_t *bytes=request+fixed;
    size_t length=header->length-fixed;
    while (length) {
        struct rd_route_attribute attr;
        const uint8_t *payload=rd_ipv4_attr(&bytes,&length,&attr);
        if (!payload || attr.type>RD_IFA_PROTO || (seen&(1U<<attr.type))) return EINVAL;
        seen|=1U<<attr.type;
        size_t size=attr.length-sizeof(attr);
        if (attr.type==RD_IFA_CACHEINFO) {
            uint32_t lifetime[4];
            if (size!=sizeof(lifetime)) return EINVAL;
            memcpy(lifetime,payload,sizeof(lifetime));
            if (!lifetime[1] || lifetime[0]!=lifetime[1]) return ENOTSUP;
        } else if (attr.type==RD_IFA_LABEL) {
            char name[IFNAMSIZ];
            if (rd_linux_ifname(interface,name) || size!=strlen(name)+1 ||
                memcmp(name,payload,size)) return ENOTSUP;
        } else if (attr.type==RD_IFA_PROTO) {
            if (size!=1) return EINVAL;
        } else if (attr.type==RD_IFA_RT_PRIORITY) {
            if (size!=sizeof(uint32_t)) return EINVAL;
            /* The connected route belongs to the native address. */
        } else {
            if (size!=sizeof(uint32_t)) return EINVAL;
            uint32_t *field;
            switch (attr.type) {
            case RD_IFA_ADDRESS: field=&address; break;
            case RD_IFA_LOCAL: field=&local; break;
            case RD_IFA_BROADCAST: field=&broadcast; break;
            case RD_IFA_FLAGS: field=&flags; break;
            default: return ENOTSUP;
            }
            memcpy(field,payload,sizeof(*field));
        }
    }
    if (!local) local=address;
    if (!local || IN_MULTICAST(ntohl(local)) || local==INADDR_BROADCAST) return EINVAL;
    if ((address && address!=local) || (flags&~(RD_IFA_PERMANENT|RD_IFA_NOPREFIXROUTE)))
        return ENOTSUP;
    return rd_linux_if_ipv4_address(interface,generation,message.index,local,
        rd_ipv4_mask(message.prefix),broadcast,operation);
}

static int
rd_route_ipv4_route(ifnet_t interface,uint64_t generation,const struct rd_route_header *header,
    const uint8_t *request)
{
    uint32_t operation;
    int error=rd_ipv4_operation(header,&operation);
    if (error) return error;
    struct rd_route_entry message;
    size_t fixed=sizeof(*header)+sizeof(message);
    if (header->length<fixed) return EINVAL;
    memcpy(&message,request+sizeof(*header),sizeof(message));
    if (message.family!=AF_INET || message.source_prefix || message.tos || message.flags ||
        (message.type!=RD_RTN_UNICAST && !(operation==RD_IPV4_DELETE && message.type==0)) ||
        (message.scope!=0 && message.scope!=RD_RT_SCOPE_LINK &&
        !(operation==RD_IPV4_DELETE && message.scope==255))) return ENOTSUP;
    if (message.destination_prefix>32) return EINVAL;

    struct rd_ipv4_route_metadata metadata={.protocol=message.protocol,.scope=message.scope};
    uint32_t destination=0,index=0,gateway=0,table=message.table,seen=0;
    const uint8_t *bytes=request+fixed;
    size_t length=header->length-fixed;
    while (length) {
        struct rd_route_attribute attr;
        const uint8_t *payload=rd_ipv4_attr(&bytes,&length,&attr);
        if (!payload || attr.type>RD_RTA_EXPIRES || (seen&(1U<<attr.type))) return EINVAL;
        seen|=1U<<attr.type;
        size_t size=attr.length-sizeof(attr);
        if (attr.type==RD_RTA_PREF) {
            if (size!=1) return EINVAL;
            if (payload[0]) return ENOTSUP;
            continue;
        }
        if (size!=sizeof(uint32_t)) return EINVAL;
        uint32_t *field;
        switch (attr.type) {
        case RD_RTA_DST: field=&destination; break;
        case RD_RTA_OIF: field=&index; break;
        case RD_RTA_GATEWAY: field=&gateway; break;
        case RD_RTA_PREFSRC: field=&metadata.preferred; break;
        case RD_RTA_PRIORITY: field=&metadata.priority; break;
        case RD_RTA_EXPIRES: continue; /* DHCP networkd owns expiry and renewal. */
        case RD_RTA_TABLE: field=&table; break;
        default: return ENOTSUP;
        }
        memcpy(field,payload,sizeof(*field));
    }
    if (!index || (message.destination_prefix && !(seen&(1U<<RD_RTA_DST)))) return EINVAL;
    if (table!=RD_RT_TABLE_MAIN || (gateway && message.scope==RD_RT_SCOPE_LINK)) return ENOTSUP;
    uint32_t mask=rd_ipv4_mask(message.destination_prefix);
    if (destination&~mask) return EINVAL;
    /* Darwin selects one route per prefix and interface scope. The Linux
     * priority cannot select among multiple routes within that scope. */
    return rd_linux_if_ipv4_route(interface,generation,index,destination,mask,gateway,
        &metadata,operation);
}
