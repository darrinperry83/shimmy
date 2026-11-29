/* Native ifnet-backed sysfs device discovery and domain-local coldplug. */
int rd_linux_ifname(ifnet_t, char [IFNAMSIZ]);
void rd_linux_if_info(ifnet_t, uint16_t *, uint32_t *);
uint8_t rd_linux_if_operstate(ifnet_t, const char *, uint32_t);
int rd_linux_net_uevent(uint64_t, const char *, const char *, uint32_t, const char *);

static bool rd_rt_name(struct componentname *,const char *);
static int rd_rt_dirent(uio_t,const char *,uint64_t,uint8_t,uint64_t,int *);

static const struct {
    enum rd_rt_key key;
    const char *name;
} rd_rt_net_attrs[] = {
    {RD_SYS_NET_SUBSYSTEM,"subsystem"},{RD_SYS_NET_UEVENT,"uevent"},
    {RD_SYS_NET_IFINDEX,"ifindex"},{RD_SYS_NET_TYPE,"type"},
    {RD_SYS_NET_ADDRESS,"address"},{RD_SYS_NET_FLAGS,"flags"},
    {RD_SYS_NET_MTU,"mtu"},{RD_SYS_NET_OPERSTATE,"operstate"},
    {RD_SYS_NET_CARRIER,"carrier"},
};

static bool
rd_rt_net_live(const struct rd_rt_node *node)
{
    ifnet_t current=NULL;
    if(ifnet_find_by_name(node->ifname,&current))return false;
    bool live=current==node->interface;
    ifnet_release(current);
    return live;
}

static int
rd_rt_net_link(const struct rd_rt_node *node,char *text,size_t capacity)
{
    int length;
    if(node->key==RD_SYS_NET_ALIAS)
        length=snprintf(text,capacity,"../../devices/virtual/net/%s",node->ifname);
    else if(node->key==RD_SYS_NET_SUBSYSTEM)
        length=snprintf(text,capacity,"../../../../class/net");
    else return -EINVAL;
    return length<0||(size_t)length>=capacity?-EOVERFLOW:length;
}

static int
rd_rt_net_lookup(struct rd_rt_node *parent,struct vnop_lookup_args *ap)
{
    struct componentname *cn=ap->a_cnp;
    if(parent->interface){
        if(parent->key!=RD_SYS_NET_INTERFACE)return ENOTDIR;
        if(!rd_rt_net_live(parent))return ENOENT;
        if(rd_rt_name(cn,".."))
            return rd_rt_node_get(parent->fs,RD_SYS_VIRTUAL_NET,0,0,NULL,NULLVP,NULL,ap->a_vpp);
        for(size_t i=0;i<sizeof(rd_rt_net_attrs)/sizeof(rd_rt_net_attrs[0]);i++){
            if(rd_rt_name(cn,rd_rt_net_attrs[i].name))
                return rd_rt_node_get(parent->fs,rd_rt_net_attrs[i].key,0,parent->unique,
                    parent->interface,ap->a_dvp,cn,ap->a_vpp);
        }
        return ENOENT;
    }
    if(!cn->cn_namelen||cn->cn_namelen>=IFNAMSIZ)return ENOENT;
    char name[IFNAMSIZ]={};
    memcpy(name,cn->cn_nameptr,cn->cn_namelen);
    ifnet_t interface=NULL;
    if(ifnet_find_by_name(name,&interface))return ENOENT;
    enum rd_rt_key key=parent->key==RD_SYS_CLASS_NET?RD_SYS_NET_ALIAS:RD_SYS_NET_INTERFACE;
    int error=rd_rt_node_get(parent->fs,key,0,ifnet_index(interface),
        interface,ap->a_dvp,cn,ap->a_vpp);
    ifnet_release(interface);
    return error;
}

static int
rd_rt_compare_ifindex(const void *lhs,const void *rhs)
{
    uint32_t left=ifnet_index(*(ifnet_t const *)lhs),right=ifnet_index(*(ifnet_t const *)rhs);
    return left<right?-1:left>right;
}

static int
rd_rt_net_readdir(struct rd_rt_node *node,uio_t uio,int *count,int *eof)
{
    uint64_t offset=uio_offset(uio);
    int error=0;
    if(node->interface){
        if(!rd_rt_net_live(node))return ENOENT;
        for(size_t i=0;i<sizeof(rd_rt_net_attrs)/sizeof(rd_rt_net_attrs[0]);i++){
            if(offset>=i+3)continue;
            enum rd_rt_key key=rd_rt_net_attrs[i].key;
            error=rd_rt_dirent(uio,rd_rt_net_attrs[i].name,(node->unique<<8)|key,
                key==RD_SYS_NET_SUBSYSTEM?DT_LNK:DT_REG,i+3,count);
            if(error)break;
        }
    }else{
        ifnet_t *interfaces=NULL;
        uint32_t total=0;
        error=ifnet_list_get(IFNET_FAMILY_ANY,&interfaces,&total);
        if(error==ENXIO){if(eof)*eof=1;return 0;}
        if(error)return error;
        qsort(interfaces,total,sizeof(*interfaces),rd_rt_compare_ifindex);
        bool alias=node->key==RD_SYS_CLASS_NET;
        for(uint32_t i=0;i<total;i++){
            uint64_t index=ifnet_index(interfaces[i]);
            char name[IFNAMSIZ];
            if(!index||offset>=index+2||rd_linux_ifname(interfaces[i],name))continue;
            uint64_t ino=(index<<8)|(alias?RD_SYS_NET_ALIAS:RD_SYS_NET_INTERFACE);
            error=rd_rt_dirent(uio,name,ino,alias?DT_LNK:DT_DIR,index+2,count);
            if(error)break;
        }
        ifnet_list_free(interfaces);
    }
    if(!error&&eof)*eof=1;
    return error;
}

static int
rd_rt_net_read(const struct rd_rt_node *node,char *text,size_t capacity)
{
    if(!rd_rt_net_live(node))return -ENOENT;
    ifnet_t interface=node->interface;
    switch(node->key){
    case RD_SYS_NET_UEVENT:
        return snprintf(text,capacity,"INTERFACE=%s\nIFINDEX=%u\n",node->ifname,ifnet_index(interface));
    case RD_SYS_NET_IFINDEX:
        return snprintf(text,capacity,"%u\n",ifnet_index(interface));
    case RD_SYS_NET_MTU:
        return snprintf(text,capacity,"%u\n",ifnet_mtu(interface));
    case RD_SYS_NET_ADDRESS: {
        uint8_t bytes[32],size=ifnet_addrlen(interface);
        if(size>sizeof(bytes))return -EOVERFLOW;
        if(size){
            int error=ifnet_lladdr_copy_bytes(interface,bytes,size);
            if(error)return -error;
        }
        uint32_t offset=0;
        if(capacity<(size_t)size*3+2)return -EOVERFLOW;
        for(uint8_t i=0;i<size;i++)
            offset+=snprintf(text+offset,capacity-offset,i?":%02x":"%02x",bytes[i]);
        text[offset++]='\n';
        return offset;
    }
    default: break;
    }
    uint16_t type;
    uint32_t flags;
    rd_linux_if_info(interface,&type,&flags);
    if(node->key==RD_SYS_NET_TYPE)return snprintf(text,capacity,"%u\n",type);
    if(node->key==RD_SYS_NET_FLAGS)return snprintf(text,capacity,"0x%x\n",flags&~0x40U);
    uint8_t state=rd_linux_if_operstate(interface,node->ifname,flags);
    if(node->key==RD_SYS_NET_OPERSTATE)
        return snprintf(text,capacity,"%s\n",state==6?"up":state==2?"down":"unknown");
    if(node->key==RD_SYS_NET_CARRIER){
        if(!(flags&1)||!state)return -EINVAL;
        return snprintf(text,capacity,"%u\n",state==6);
    }
    return -EINVAL;
}
