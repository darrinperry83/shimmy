/* Linux Generic Netlink control for the kernel's registered families. */
enum {
    RD_GENL_CONTROL=16, RD_GENL_NEWFAMILY=1, RD_GENL_GETFAMILY=3,
    RD_CTRL_ID=1, RD_CTRL_NAME=2, RD_CTRL_VERSION=3, RD_CTRL_HDRSIZE=4,
    RD_CTRL_MAXATTR=5, RD_CTRL_OPS=6, RD_CTRL_GROUPS=7,
};
struct rd_genl_header { uint8_t command, version; uint16_t reserved; };
_Static_assert(sizeof(struct rd_genl_header)==4,"Linux Generic Netlink header");
static const char rd_genl_control_name[]="nlctrl";
static const char rd_genl_notify_name[]="notify";

static size_t
rd_genl_nest(struct rd_route_dump *reply, uint16_t type)
{
    struct rd_route_attribute attribute={.type=type};
    size_t start=reply->used;
    rd_route_put(reply,&attribute,sizeof(attribute));
    return start;
}

static void
rd_genl_end_nest(struct rd_route_dump *reply, size_t start)
{
    if (reply->error) return;
    uint16_t length=(uint16_t)(reply->used-start);
    memcpy(reply->bytes+start,&length,sizeof(length));
}

static void
rd_genl_control_family(struct rd_route_dump *reply)
{
    const struct rd_genl_header header={.command=RD_GENL_NEWFAMILY,.version=2};
    const uint16_t id=RD_GENL_CONTROL;
    const uint32_t version=2, zero=0, operation=RD_GENL_GETFAMILY, group=RD_GENL_NOTIFY_GROUP;
    const uint32_t op_flags=0x0e; /* Command, dump and attribute policy. */
    size_t start=reply->used;
    rd_route_put(reply,NULL,sizeof(struct rd_route_header));
    rd_route_put(reply,&header,sizeof(header));
    rd_route_attr(reply,RD_CTRL_NAME,rd_genl_control_name,sizeof(rd_genl_control_name));
    rd_route_attr(reply,RD_CTRL_ID,&id,sizeof(id));
    rd_route_attr(reply,RD_CTRL_VERSION,&version,sizeof(version));
    rd_route_attr(reply,RD_CTRL_HDRSIZE,&zero,sizeof(zero));
    rd_route_attr(reply,RD_CTRL_MAXATTR,&zero,sizeof(zero));
    size_t operations=rd_genl_nest(reply,RD_CTRL_OPS);
    size_t operation_entry=rd_genl_nest(reply,1);
    rd_route_attr(reply,1,&operation,sizeof(operation));
    rd_route_attr(reply,2,&op_flags,sizeof(op_flags));
    rd_genl_end_nest(reply,operation_entry);
    rd_genl_end_nest(reply,operations);
    size_t groups=rd_genl_nest(reply,RD_CTRL_GROUPS);
    size_t group_entry=rd_genl_nest(reply,1);
    rd_route_attr(reply,2,&group,sizeof(group));
    rd_route_attr(reply,1,rd_genl_notify_name,sizeof(rd_genl_notify_name));
    rd_genl_end_nest(reply,group_entry);
    rd_genl_end_nest(reply,groups);
    rd_route_header(reply,start,RD_GENL_CONTROL);
}

static int
rd_genl_find_family(const uint8_t *bytes, size_t length, bool dump)
{
    bool have_id=false, have_name=false, found=true;
    while (length) {
        struct rd_route_attribute attribute;
        if (length<sizeof(attribute)) return EINVAL;
        memcpy(&attribute,bytes,sizeof(attribute));
        size_t padded=(attribute.length+3U)&~3U;
        if (attribute.length<sizeof(attribute) || padded>length) return EINVAL;
        const uint8_t *payload=bytes+sizeof(attribute);
        size_t size=attribute.length-sizeof(attribute);
        if (attribute.type==RD_CTRL_ID && !have_id && size==sizeof(uint16_t)) {
            uint16_t id;
            memcpy(&id,payload,sizeof(id));
            have_id=true;
            found=found && id==RD_GENL_CONTROL;
        } else if (attribute.type==RD_CTRL_NAME && !have_name &&
            size>=2 && size<=16 && strnlen((const char *)payload,size)==size-1) {
            have_name=true;
            found=found && size==sizeof(rd_genl_control_name) &&
                !memcmp(payload,rd_genl_control_name,size);
        } else {
            return EINVAL;
        }
        bytes+=padded;
        length-=padded;
    }
    if (dump) return have_id || have_name?EINVAL:0;
    if (!have_id && !have_name) return EINVAL;
    return found?0:ENOENT;
}

static int
rd_netlink_generic_send(proc_t p, struct rd_uevent *endpoint, uio_t uio,
    const struct rd_sock_msg *msg, uint64_t address_length, int64_t *result)
{
    uint8_t request[RD_ROUTE_REQUEST_MAX];
    struct rd_route_header header;
    ssize_t length;
    int error=rd_netlink_read_kernel_request(uio,msg,address_length,request,&header,&length);
    if (error) return error;
    struct rd_netlink_address local={.family=RD_AF_NETLINK};
    error=rd_uevent_bind_address(p,endpoint,&local,true);
    if (error) return error;
    struct rd_genl_header genl;
    size_t prefix=sizeof(header)+sizeof(genl);
    bool dump=(header.flags&RD_NL_DUMP)==RD_NL_DUMP;
    if (header.length<prefix || !(header.flags&RD_NL_REQUEST) ||
        (header.flags&~(RD_NL_REQUEST|RD_NL_ACK|(dump?RD_NL_DUMP:0)))) {
        error=EINVAL;
    } else if (header.type!=RD_GENL_CONTROL) {
        error=ENOENT;
    } else {
        memcpy(&genl,request+sizeof(header),sizeof(genl));
        if (genl.command!=RD_GENL_GETFAMILY) error=ENOTSUP;
        else if (genl.reserved) error=EINVAL;
        else error=rd_genl_find_family(request+prefix,header.length-prefix,dump);
    }
    if (error) {
        error=rd_route_ack(endpoint,&header,request,local.port,error);
    } else {
        uint8_t bytes[192]={};
        struct rd_route_dump reply={.bytes=bytes,.capacity=sizeof(bytes),
            .sequence=header.sequence,.port=local.port,.flags=dump?RD_ROUTE_MULTI:0};
        rd_genl_control_family(&reply);
        if (dump) {
            size_t done=reply.used;
            rd_route_put(&reply,NULL,sizeof(struct rd_route_header)+sizeof(int32_t));
            rd_route_header(&reply,done,3);
        }
        error=rd_route_send_dump(endpoint,&reply);
        if (!error && !dump && (header.flags&RD_NL_ACK))
            error=rd_route_ack(endpoint,&header,request,local.port,0);
    }
    if (!error) *result=length;
    return error;
}
