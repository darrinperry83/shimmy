/* Netlink monitor addresses and membership are domain scoped. Native socket
 * queues own datagrams, blocking I/O and readiness notifications. */
#include <net/bpf_private.h>
enum {
 RD_AF_NETLINK=16, RD_NETLINK_ROUTE=0, RD_NETLINK_KOBJECT_UEVENT=15,
 RD_NETLINK_GENERIC=16, RD_SOL_NETLINK=270,
 RD_NETLINK_ADD_MEMBERSHIP=1, RD_NETLINK_DROP_MEMBERSHIP=2,
 RD_NETLINK_PKTINFO=3, RD_NETLINK_LIST_MEMBERSHIPS=9, RD_NETLINK_GET_STRICT_CHK=12,
 RD_ROUTE_LINK_GROUP=1, RD_ROUTE_IPV4_ADDR_GROUP=5, RD_ROUTE_IPV6_ADDR_GROUP=9,
 RD_ROUTE_IPV4_ROUTE_GROUP=7, RD_ROUTE_IPV6_ROUTE_GROUP=11,
 RD_GENL_NOTIFY_GROUP=16,
 RD_UEVENT_KERNEL_GROUP=1, RD_UEVENT_USER_GROUP=2, RD_UEVENT_GROUPS=3,
 RD_SO_ATTACH_FILTER=26, RD_SO_DETACH_FILTER=27, RD_UEVENT_FILTER_LIMIT=512,
};
struct rd_netlink_address {uint16_t family,pad;uint32_t port,groups;};
_Static_assert(sizeof(struct rd_netlink_address)==12,"Linux sockaddr_nl");
struct rd_uevent_filter_program {uint16_t count;uint16_t pad[3];user_addr_t instructions;};
_Static_assert(sizeof(struct rd_uevent_filter_program)==16,"Linux sock_fprog");
struct rd_uevent {
 struct rd_uevent *next;
 struct rd_sock *owner;
 struct bpf_insn *filter;
 unsigned filter_count;
 uint32_t port,groups;
 int type,protocol;
 bool pktinfo,strict_check;
};
static LCK_MTX_DECLARE(rd_uevent_lock,&rd_sock_group);
static struct rd_uevent *rd_uevents;
static uint32_t rd_uevent_port=UINT32_MAX;
static uint64_t rd_uevent_sequence;
static int rd_route_events_init(void);
static unsigned rd_route_ports;

static uint32_t
rd_uevent_supported_groups(const struct rd_uevent *endpoint)
{
 /* Route subscription IDs are independent of the native event producers.
  * sockaddr_nl and the current membership storage cover the first 32 groups. */
 if(endpoint->protocol==RD_NETLINK_ROUTE)return UINT32_MAX;
 if(endpoint->protocol==RD_NETLINK_GENERIC)return 1U<<(RD_GENL_NOTIFY_GROUP-1);
 return RD_UEVENT_GROUPS;
}

static void rd_uevent_close(struct rd_uevent *endpoint)
{
 lck_mtx_lock(&rd_uevent_lock);
 struct rd_uevent **link=&rd_uevents;
 while(*link!=endpoint)link=&(*link)->next;
 *link=endpoint->next;
 if(endpoint->protocol==RD_NETLINK_ROUTE)os_atomic_dec(&rd_route_ports,relaxed);
 lck_mtx_unlock(&rd_uevent_lock);
 if(endpoint->filter)kfree_data(endpoint->filter,endpoint->filter_count*sizeof(*endpoint->filter));
 kfree_type(struct rd_uevent,endpoint);
}

static int rd_uevent_create(proc_t p,uint32_t type,int protocol,int *result)
{
 if(protocol!=RD_NETLINK_KOBJECT_UEVENT&&protocol!=RD_NETLINK_ROUTE&&
     protocol!=RD_NETLINK_GENERIC)return EAFNOSUPPORT;
 if(type&~0x8080fU)return EINVAL;
 if((type&15)!=2&&(type&15)!=3)return ESOCKTNOSUPPORT;
 uint64_t domain=rd_linux_domain_id(p);
 if(!domain)return EACCES;
 if(protocol==RD_NETLINK_ROUTE){
  int error=rd_route_events_init();
  if(error)return error;
 }
 struct rd_uevent *endpoint=kalloc_type(struct rd_uevent,Z_WAITOK|Z_ZERO);
 struct fileproc *fp=NULL;struct rd_sock *owner=NULL;int fd=-1;
 int error=rd_sock_prepare(p,1,(type&~15U)|2,0,&fp,&fd,&owner);
 if(error){kfree_type(struct rd_uevent,endpoint);return error;}
 owner->uevent=endpoint;endpoint->owner=owner;endpoint->type=type&15;endpoint->protocol=protocol;
 lck_mtx_lock(&rd_uevent_lock);
 if(protocol==RD_NETLINK_ROUTE)os_atomic_inc(&rd_route_ports,relaxed);
 endpoint->next=rd_uevents;rd_uevents=endpoint;
 lck_mtx_unlock(&rd_uevent_lock);
 rd_sock_register(owner);
 proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);
 *result=fd;return 0;
}

static bool rd_uevent_port_taken(uint64_t domain,int protocol,uint32_t port)
{
 for(struct rd_uevent *it=rd_uevents;it;it=it->next)
  if(it->owner->domain==domain&&it->protocol==protocol&&it->port==port)return true;
 return false;
}

static int rd_uevent_copy_option(uint32_t value,const uint64_t a[6])
{
 uint32_t length;
 if(copyin(a[4],&length,sizeof(length)))return EFAULT;
 length=MIN(length,(uint32_t)sizeof(value));
 if(length&&copyout(&value,a[3],length))return EFAULT;
 return copyout(&length,a[4],sizeof(length));
}

static int rd_uevent_copy_address(const struct rd_netlink_address *address,user_addr_t output,user_addr_t size)
{
 int32_t length;
 if(copyin(size,&length,sizeof(length)))return EFAULT;
 if(length<0)return EINVAL;
 length=MIN(length,(int32_t)sizeof(*address));
 if(length&&copyout(address,output,(size_t)length))return EFAULT;
 length=sizeof(*address);
 return copyout(&length,size,sizeof(length));
}

static int
rd_uevent_bind_address(proc_t p,struct rd_uevent *endpoint,struct rd_netlink_address *address,bool autobind)
{
 if(address->family!=RD_AF_NETLINK)return EINVAL;
 if(address->groups&~rd_uevent_supported_groups(endpoint))return EINVAL;
 int error=0;
 lck_mtx_lock(&rd_uevent_lock);
 if(endpoint->port&&address->port&&address->port!=endpoint->port)error=EINVAL;
 else if(!endpoint->port){
  uint64_t domain=endpoint->owner->domain;
  int protocol=endpoint->protocol;
  uint32_t port=address->port;
  if(port&&rd_uevent_port_taken(domain,protocol,port))error=EADDRINUSE;
  if(!port){
   port=(uint32_t)rd_linux_pid_public(p,proc_getpid(p));
   if(!port||rd_uevent_port_taken(domain,protocol,port)){
    do {
     if(rd_uevent_port<=INT32_MAX)rd_uevent_port=UINT32_MAX;
     port=rd_uevent_port--;
    }while(rd_uevent_port_taken(domain,protocol,port));
   }
  }
  if(!error)endpoint->port=port;
 }
 if(!error){
  if(!autobind)endpoint->groups=address->groups;
  address->port=endpoint->port;
  address->groups=endpoint->groups;
 }
 lck_mtx_unlock(&rd_uevent_lock);
 return error;
}

static int rd_uevent_bind(proc_t p,struct rd_uevent *endpoint,const uint64_t a[6])
{
 struct rd_netlink_address address;
 if(a[2]<sizeof(address))return EINVAL;
 if(copyin(a[1],&address,sizeof(address)))return EFAULT;
 return rd_uevent_bind_address(p,endpoint,&address,false);
}

static int rd_load_socket_filter(user_addr_t address,uint64_t size,
    struct bpf_insn **result,unsigned *count_out)
{
 struct bpf_insn *filter;
 unsigned count;
  struct rd_uevent_filter_program program;
  if(size!=sizeof(program))return EINVAL;
  if(copyin(address,&program,sizeof(program)))return EFAULT;
  count=program.count;
  if(!count||count>RD_UEVENT_FILTER_LIMIT)return EINVAL;
  size_t bytes=count*sizeof(*filter);
  filter=kalloc_data(bytes,Z_WAITOK);
  if(!filter)return ENOMEM;
  if(copyin(program.instructions,filter,bytes)){
   kfree_data(filter,bytes);return EFAULT;
  }
  /* The UAPI uses classic BPF. Limit this path to instructions with matching
   * Linux and XNU packet semantics; the native validator checks control flow. */
  bool valid=true;
  for(unsigned i=0;i<count;i++){
   uint16_t code=filter[i].code;
   if(code!=(BPF_LD|BPF_W|BPF_ABS)&&code!=(BPF_LD|BPF_H|BPF_ABS)&&
       code!=(BPF_LD|BPF_B|BPF_ABS)&&code!=(BPF_LD|BPF_W|BPF_LEN)&&
       code!=(BPF_JMP|BPF_JEQ|BPF_K)&&code!=(BPF_JMP|BPF_JGE|BPF_K)&&
       code!=(BPF_JMP|BPF_JSET|BPF_K)&&code!=(BPF_JMP|BPF_JGE|BPF_X)&&
       code!=(BPF_LDX|BPF_B|BPF_MSH)&&code!=(BPF_LD|BPF_W|BPF_IND)&&
       code!=(BPF_LD|BPF_H|BPF_IND)&&code!=(BPF_LD|BPF_B|BPF_IND)&&
       code!=(BPF_MISC|BPF_TXA)&&code!=(BPF_MISC|BPF_TAX)&&
       code!=(BPF_ALU|BPF_ADD|BPF_K)&&code!=(BPF_ALU|BPF_AND|BPF_K)&&code!=(BPF_RET|BPF_K)){
    valid=false;break;
   }
  }
  if(!valid||!bpf_validate(filter,(int)count)){
   kfree_data(filter,bytes);return EINVAL;
  }
 *result=filter;*count_out=count;
 return 0;
}

static int rd_uevent_set_filter(struct rd_uevent *endpoint,uint64_t option,user_addr_t address,uint64_t size)
{
 struct bpf_insn *filter=NULL;
 unsigned count=0;
 if(option==RD_SO_ATTACH_FILTER){
  int error=rd_load_socket_filter(address,size,&filter,&count);
  if(error)return error;
 }
 lck_mtx_lock(&rd_uevent_lock);
 struct bpf_insn *old=endpoint->filter;
 unsigned old_count=endpoint->filter_count;
 bool had_filter=old!=NULL;
 endpoint->filter=filter;endpoint->filter_count=count;
 lck_mtx_unlock(&rd_uevent_lock);
 if(old)kfree_data(old,old_count*sizeof(*old));
 return !filter&&!had_filter?ENOENT:0;
}

static int rd_uevent_call(proc_t p,struct rd_uevent *endpoint,uint64_t nr,const uint64_t a[6])
{
 if(nr==200)return rd_uevent_bind(p,endpoint,a);
 if(nr==204){
  struct rd_netlink_address address={.family=RD_AF_NETLINK};
  lck_mtx_lock(&rd_uevent_lock);
  address.port=endpoint->port;address.groups=endpoint->groups;
  lck_mtx_unlock(&rd_uevent_lock);
  return rd_uevent_copy_address(&address,a[1],a[2]);
 }
 if(nr==205)return ENOTCONN;
 if(nr==208&&a[1]==1&&(a[2]==RD_SO_ATTACH_FILTER||a[2]==RD_SO_DETACH_FILTER))
  return rd_uevent_set_filter(endpoint,a[2],a[3],a[4]);
 bool *toggle=NULL;
 if(a[1]==RD_SOL_NETLINK){
  if(a[2]==RD_NETLINK_PKTINFO&&endpoint->protocol!=RD_NETLINK_KOBJECT_UEVENT)toggle=&endpoint->pktinfo;
  else if(a[2]==RD_NETLINK_GET_STRICT_CHK&&endpoint->protocol==RD_NETLINK_ROUTE)toggle=&endpoint->strict_check;
 }
 if(toggle){
  if(nr==209)return rd_uevent_copy_option(os_atomic_load(toggle,relaxed),a);
  if(nr==208){
   uint32_t enabled;
   if(a[4]<sizeof(enabled))return EINVAL;
   if(copyin(a[3],&enabled,sizeof(enabled)))return EFAULT;
   os_atomic_store(toggle,enabled!=0,relaxed);
   return 0;
  }
 }
 if(nr==208&&a[1]==RD_SOL_NETLINK&&(a[2]==RD_NETLINK_ADD_MEMBERSHIP||a[2]==RD_NETLINK_DROP_MEMBERSHIP)){
  uint32_t group;
  if(a[4]<sizeof(group))return EINVAL;
  if(copyin(a[3],&group,sizeof(group)))return EFAULT;
  if(group<1||group>32)return EINVAL;
  uint32_t bit=1U<<(group-1);
  if(!(bit&rd_uevent_supported_groups(endpoint)))return ENOTSUP;
  lck_mtx_lock(&rd_uevent_lock);
  if(a[2]==RD_NETLINK_ADD_MEMBERSHIP)endpoint->groups|=bit;
  else endpoint->groups&=~bit;
  lck_mtx_unlock(&rd_uevent_lock);
  return 0;
 }
 if(nr==209&&a[1]==RD_SOL_NETLINK&&a[2]==RD_NETLINK_LIST_MEMBERSHIPS){
  uint32_t groups,length;
  if(copyin(a[4],&length,sizeof(length)))return EFAULT;
  lck_mtx_lock(&rd_uevent_lock);groups=endpoint->groups;lck_mtx_unlock(&rd_uevent_lock);
  if(length>=sizeof(groups)&&copyout(&groups,a[3],sizeof(groups)))return EFAULT;
  length=sizeof(groups);
  return copyout(&length,a[4],sizeof(length));
 }
 if(nr==209&&a[1]==1){
  if(a[2]==3)return rd_uevent_copy_option((uint32_t)endpoint->type,a);
  if(a[2]==38)return rd_uevent_copy_option((uint32_t)endpoint->protocol,a);
  if(a[2]==39)return rd_uevent_copy_option(RD_AF_NETLINK,a);
 }
 if(nr==208||nr==209)return ENOPROTOOPT;
 return ENOTSUP;
}

/* The endpoint list lock protects the attached program and its lifetime. */
static bool
rd_netlink_filter(struct rd_uevent *endpoint, struct mbuf *data, size_t length)
{
 if(!endpoint->filter)return true;
 struct bpf_packet packet={.bpfp_type=BPF_PACKET_TYPE_MBUF,.bpfp_mbuf=data,.bpfp_total_length=length};
 unsigned accepted=bpf_filter(endpoint->filter,endpoint->filter_count,(u_char *)&packet,
     (unsigned)length,0);
 if(!accepted)return false;
 if(accepted<length)m_adj(data,(int)accepted-(int)length);
 return true;
}

static bool rd_sock_route_pktinfo(struct socket *so)
{
 lck_spin_lock(&rd_sock_lock);
 struct rd_sock *owner=rd_sock_find_locked(so);
 bool enabled=owner&&owner->uevent&&os_atomic_load(&owner->uevent->pktinfo,relaxed);
 lck_spin_unlock(&rd_sock_lock);
 return enabled;
}

/* The caller holds the fileproc across send, pinning this endpoint. */
static struct rd_uevent *
rd_netlink_endpoint(struct socket *so)
{
 lck_spin_lock(&rd_sock_lock);
 struct rd_sock *owner=rd_sock_find_locked(so);
 struct rd_uevent *endpoint=owner?owner->uevent:NULL;
 lck_spin_unlock(&rd_sock_lock);
 return endpoint;
}

static int rd_sock_receive_name(struct socket *so,struct sockaddr *from,struct mbuf *control,user_addr_t output,user_addr_t size)
{
 if(rd_packet_endpoint(so))return rd_packet_receive_name(from,output,size);
 if(!rd_netlink_endpoint(so))return rd_sock_name(from,output,size);
 struct rd_sock_netlink_source sender=rd_sock_netlink_source(control);
 const struct rd_netlink_address source={.family=RD_AF_NETLINK,.port=sender.port,
     .groups=sender.group?1U<<(sender.group-1):0};
 return rd_uevent_copy_address(&source,output,size);
}

/* The native datagram queue consumes data on both delivery and rejection. */
static int
rd_netlink_queue(struct rd_uevent *endpoint, struct mbuf *data,
    struct rd_sock_netlink_source sender, const struct rd_sock_cred *cred)
{
    struct rd_sock *owner=endpoint->owner;
    struct socket *so=owner->socket;
    struct sockaddr source={.sa_len=2,.sa_family=AF_UNIX};
    socket_lock(so,1);
    lck_spin_lock(&rd_sock_lock);
    bool credentials=owner->passcred;
    lck_spin_unlock(&rd_sock_lock);
    struct mbuf *control=sbcreatecontrol((caddr_t)&sender,sizeof(sender),RD_SCM_NETLINK_SOURCE,SOL_SOCKET);
    bool complete=control!=NULL;
    if (complete && credentials) {
        control->m_next=sbcreatecontrol((caddr_t)__DECONST(struct rd_sock_cred *,cred),sizeof(*cred),SCM_CREDS,SOL_SOCKET);
        complete=control->m_next!=NULL;
    }
    int error=0;
    if (!complete) {
        if (control) m_freem(control);
        m_freem(data);
        error=ENOBUFS;
    } else if (sbappendaddr(&so->so_rcv,&source,data,control,&error)) {
        sorwakeup(so);
    } else {
        if (control) m_freem(control);
        if (!error) error=ENOBUFS;
    }
    if (sender.group && error==ENOBUFS) {
        so->so_error=ENOBUFS;
        sorwakeup(so);
    }
    socket_unlock(so,1);
    return error;
}

/* Caller holds the endpoint list lock. A listener's native queue owns each
 * delivered datagram, including sender metadata and captured credentials. */
static void
rd_uevent_multicast(uint64_t domain,const void *payload,int length,
    struct rd_sock_netlink_source sender,const struct rd_sock_cred *cred,
    const struct rd_uevent *exclude)
{
 uint32_t mask=1U<<(sender.group-1);
 for(struct rd_uevent *endpoint=rd_uevents;endpoint;endpoint=endpoint->next){
  if(endpoint==exclude||endpoint->protocol!=RD_NETLINK_KOBJECT_UEVENT||
      endpoint->owner->domain!=domain||!(endpoint->groups&mask))continue;
  struct mbuf *data=m_gethdr(M_DONTWAIT,MT_DATA);
  if(data&&mbuf_copyback(data,0,length,payload,MBUF_DONTWAIT)){m_freem(data);data=NULL;}
  if(!data){
   struct socket *so=endpoint->owner->socket;
   socket_lock(so,1);
   so->so_error=ENOBUFS;
   sorwakeup(so);
   socket_unlock(so,1);
   continue;
  }
  if(!rd_netlink_filter(endpoint,data,(size_t)length)){m_freem(data);continue;}
  (void)rd_netlink_queue(endpoint,data,sender,cred);
 }
}

static int
rd_uevent_send(proc_t p,struct rd_uevent *endpoint,uio_t uio,
    const struct rd_sock_msg *msg,uint64_t address_length,int64_t *result)
{
 if(msg->controllen)return ENOTSUP;
 if(!msg->name)return EDESTADDRREQ;
 if(address_length<sizeof(struct rd_netlink_address))return EINVAL;
 struct rd_netlink_address target;
 if(copyin(msg->name,&target,sizeof(target)))return EFAULT;
 if(target.family!=RD_AF_NETLINK)return EAFNOSUPPORT;
 /* Leave the kernel group and the kernel port exclusively kernel-owned. */
 if(target.port||target.groups!=RD_UEVENT_USER_GROUP)return ENOTSUP;
 uint64_t domain=rd_linux_domain_id(p);
 kauth_cred_t current=kauth_cred_get();
 if(!domain||domain!=endpoint->owner->domain||!kauth_cred_issuser(current))return EPERM;
#if CONFIG_MACF_SOCKET_SUBSET
 int policy=mac_socket_check_send(current,endpoint->owner->socket,NULL);
 if(policy)return policy;
#endif
 enum { RD_UEVENT_MAX_USER_PAYLOAD=65536 };
 ssize_t size=uio_resid(uio);
 if(size<=0||size>RD_UEVENT_MAX_USER_PAYLOAD)return EMSGSIZE;
 struct rd_netlink_address local={.family=RD_AF_NETLINK};
 int error=rd_uevent_bind_address(p,endpoint,&local,true);
 if(error)return error;
 uint8_t *payload=kalloc_data((size_t)size,Z_WAITOK);
 if(!payload)return ENOMEM;
 error=uiomove(payload,(int)size,uio);
 if(!error){
  struct rd_sock_cred cred={rd_linux_pid_public(p,proc_getpid(p)),kauth_cred_getruid(current),
      kauth_cred_getrgid(current)};
  struct rd_sock_netlink_source sender={.group=2,.port=local.port};
  lck_mtx_lock(&rd_uevent_lock);
  rd_uevent_multicast(domain,payload,(int)size,sender,&cred,endpoint);
  lck_mtx_unlock(&rd_uevent_lock);
  *result=size;
 }
 kfree_data(payload,(size_t)size);
 return error;
}

static int
rd_uevent_publish(uint64_t domain,const char *action,const char *path,
    const char *subsystem,const char *interface,uint32_t index,const char *synth_uuid)
{
 char event[384];
 lck_mtx_lock(&rd_uevent_lock);
 int length=snprintf(event,sizeof(event),"%s@%s%cACTION=%s%cDEVPATH=%s%cSUBSYSTEM=%s%cSEQNUM=%llu",
     action,path,0,action,0,path,0,subsystem,0,++rd_uevent_sequence);
 if(interface&&length>=0&&(size_t)length<sizeof(event)){
  int added=snprintf(event+length,sizeof(event)-length,"%cINTERFACE=%s%cIFINDEX=%u%cSYNTH_UUID=%s",
      0,interface,0,index,0,synth_uuid?synth_uuid:"0");
  length=added<0?added:length+added;
 }
 if(length<0||(size_t)length>=sizeof(event)){
  lck_mtx_unlock(&rd_uevent_lock);return EOVERFLOW;
 }
 struct rd_sock_netlink_source sender={.group=1};
 struct rd_sock_cred kernel_cred={};
 rd_uevent_multicast(domain,event,length+1,sender,&kernel_cred,NULL);
 lck_mtx_unlock(&rd_uevent_lock);
 return 0;
}

/* Called from kernel object backends with kernel-owned action/path data. */
int
rd_linux_uevent_publish(uint64_t domain,const char *action,const char *path,const char *subsystem)
{
 return rd_uevent_publish(domain,action,path,subsystem,NULL,0,NULL);
}

int rd_linux_net_uevent(uint64_t,const char *,const char *,uint32_t,const char *);

int
rd_linux_net_uevent(uint64_t domain,const char *action,const char *interface,uint32_t index,
    const char *synth_uuid)
{
 char path[80];
 int length=snprintf(path,sizeof(path),"/devices/virtual/net/%s",interface);
 if(length<0||(size_t)length>=sizeof(path))return EOVERFLOW;
 return rd_uevent_publish(domain,action,path,"net",interface,index,synth_uuid);
}
