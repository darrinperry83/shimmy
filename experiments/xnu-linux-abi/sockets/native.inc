/* Linux AF_UNIX sockets over native socket/fileglob/uio/sockbuf lifetimes. */
#include "rdxnu_linux_state.h"
#include <sys/un.h>
#include <netinet/in.h>
static int rd_sock_native_family(int);
static int rd_sock_linux_family(int);
int rd_linux_socket_errno(int);
bool rd_linux_cap_authorize(kauth_cred_t,unsigned);
unsigned rd_linux_groups_snapshot(proc_t,gid_t [NGROUPS]);
static LCK_GRP_DECLARE(rd_sock_group,"rd_linux_socket");
static LCK_SPIN_DECLARE(rd_sock_lock,&rd_sock_group);
struct rd_sock_cred {int32_t pid;uint32_t uid,gid;};
struct rd_sock_identity {
 struct rd_sock_cred cred;
 unsigned group_count;
 gid_t groups[NGROUPS];
};
struct rd_uevent;
struct rd_packet;
struct rd_udp_error;
struct rd_sock {
 struct fileops ops;
 struct rd_sock *next;
 struct socket *socket;
 struct rd_uevent *uevent;
 struct rd_packet *packet;
 uint64_t domain;
 bool passcred,file_owned,peer_valid;
 unsigned timestamp;
 bool recv_errors;
 struct rd_udp_error *error_first,*error_last;
 unsigned error_count;
 uint32_t unicast_if; /* protected by the native socket lock */
 int32_t priority; /* Linux SO_PRIORITY value, protected by the native socket lock */
 struct rd_sock_identity own,peer;
};
enum {
 RD_SO_TIMESTAMP = 29,
 RD_SO_TIMESTAMPNS = 35,
 RD_SO_PEERGROUPS = 59,
 RD_SCM_NETLINK_SOURCE = 0x52444752,
 RD_SCM_PACKET_TIME = 0x52445453, /* Private, native Unix queue metadata. */
 RD_SCM_PACKET_AUX = 0x52445041,
};
struct rd_packet_aux {
 uint32_t status,length,snaplen;
 uint16_t mac,net,vlan,tpid;
};
struct rd_sock_netlink_source {uint32_t group,port;};
#define RD_SOCK_BUCKETS 256
static struct rd_sock *rd_socks[RD_SOCK_BUCKETS];
static uint32_t rd_sock_live;
SYSCTL_UINT(_kern,OID_AUTO,rdxnu_socket_live,CTLFLAG_RD|CTLFLAG_LOCKED,&rd_sock_live,0,"Live Linux socket objects");
extern uint32_t rd_linux_abstract_live;
SYSCTL_UINT(_kern,OID_AUTO,rdxnu_abstract_live,CTLFLAG_RD|CTLFLAG_LOCKED,&rd_linux_abstract_live,0,"Live Linux abstract Unix bindings");
static unsigned rd_sock_hash(struct socket *so){return ((uintptr_t)so>>5)&(RD_SOCK_BUCKETS-1);}
static struct rd_sock *rd_sock_find_locked(struct socket *so)
{for(struct rd_sock *s=rd_socks[rd_sock_hash(so)];s;s=s->next)if(s->socket==so)return s;return NULL;}
static struct rd_sock_identity rd_sock_current_identity(proc_t p)
{
 struct rd_sock_identity identity={.cred={rd_linux_pid_public(p,proc_getpid(p)),kauth_getuid(),kauth_getgid()}};
 identity.group_count=rd_linux_groups_snapshot(p,identity.groups);
 return identity;
}

static int rd_sock_peer_groups(struct rd_sock *s,user_addr_t address,user_addr_t size_address)
{
 int32_t capacity;
 if(copyin(size_address,&capacity,sizeof(capacity)))return EFAULT;
 if(capacity<0)return EINVAL;
 lck_spin_lock(&rd_sock_lock);
 bool valid=s->peer_valid;
 struct rd_sock_identity peer=s->peer;
 lck_spin_unlock(&rd_sock_lock);
 if(!valid)return ENODATA;
 int32_t size=(int32_t)(peer.group_count*sizeof(gid_t));
 if(capacity<size)return copyout(&size,size_address,sizeof(size))?EFAULT:ERANGE;
 if(size&&copyout(peer.groups,address,(size_t)size))return EFAULT;
 return copyout(&size,size_address,sizeof(size));
}
bool rd_linux_socket_domain(struct socket *so,uint64_t *domain)
{
 lck_spin_lock(&rd_sock_lock);struct rd_sock *s=rd_sock_find_locked(so);
 bool owned=s!=NULL;if(owned)*domain=s->domain;lck_spin_unlock(&rd_sock_lock);return owned;
}
bool rd_linux_udp_reuseaddr(struct socket *so,struct socket *peer,bool wildcard)
{
 if(SOCK_PROTO(so)!=IPPROTO_UDP||SOCK_PROTO(peer)!=IPPROTO_UDP)return false;
 lck_spin_lock(&rd_sock_lock);
 struct rd_sock *source=rd_sock_find_locked(so),*existing=rd_sock_find_locked(peer);
 /* Inside a Linux domain both UDP endpoints opt in with SO_REUSEADDR.
  * For a native wildcard peer, require its explicit Darwin port sharing. */
 bool share=source&&(existing?source->domain==existing->domain&&
     (peer->so_options&SO_REUSEADDR):wildcard&&(peer->so_options&SO_REUSEPORT));
 lck_spin_unlock(&rd_sock_lock);
 return share;
}
int rd_linux_socket_state_kqfilter(struct fileproc *,struct knote *,struct kevent_qos_s *);
static int rd_sock_ioctl(struct fileproc *,u_long,caddr_t,vfs_context_t);
static void rd_sock_register(struct rd_sock *);
static void rd_uevent_close(struct rd_uevent *);
static void rd_packet_close(struct rd_packet *);
static void rd_udp_error_dispose(struct rd_udp_error *);
static int rd_sock_close(struct fileglob *fg,vfs_context_t ctx)
{
 struct rd_sock *s=__DECONST(struct rd_sock *,fg->fg_ops);unsigned bucket=rd_sock_hash(s->socket);
 if(s->uevent)rd_uevent_close(s->uevent);
 if(s->packet)rd_packet_close(s->packet);
 lck_spin_lock(&rd_sock_lock);struct rd_sock **link=&rd_socks[bucket];while(*link&&*link!=s)link=&(*link)->next;
 if(*link)*link=s->next;lck_spin_unlock(&rd_sock_lock);
 fg->fg_ops=&socketops;int error=socketops.fo_close(fg,ctx);
 rd_udp_error_dispose(s->error_first);kfree_type(struct rd_sock,s);os_atomic_dec(&rd_sock_live,relaxed);return error;
}
int rd_linux_unix_queue(struct socket *,u_long,caddr_t);
static int rd_sock_ioctl(struct fileproc *fp,u_long command,caddr_t data,vfs_context_t ctx)
{
 struct socket *so=fp_get_data(fp);
 if(SOCK_DOM(so)==AF_UNIX&&(command==TIOCOUTQ||command==FIONREAD))return rd_linux_unix_queue(so,command,data);
 return socketops.fo_ioctl(fp,command,data,ctx);
}
/* Darwin reports a datagram peer close as a queued reset. Linux keeps an
 * empty receive queue usable, including blocking receives after peer exit. */
bool rd_linux_socket_peer_reset(struct socket *so,int error)
{
 if(so->so_type!=SOCK_DGRAM||error!=ECONNRESET)return false;
 bool owned=false;lck_spin_lock(&rd_sock_lock);
 for(struct rd_sock *s=rd_socks[rd_sock_hash(so)];s;s=s->next)if(s->socket==so){owned=true;break;}
 lck_spin_unlock(&rd_sock_lock);return owned;
}
/* Called with native Unix socket locks, after native control internalization.
 * Record credentials and packet time before publishing the native record. */
int rd_linux_socket_metadata(struct socket *receiver,struct socket *source,proc_t sender,struct mbuf **control)
{
 lck_spin_lock(&rd_sock_lock);
 struct rd_sock *to=rd_sock_find_locked(receiver),*from=rd_sock_find_locked(source);
 bool owned=to!=NULL,source_owned=from!=NULL;
 uint64_t domain=owned?to->domain:0;
 bool permitted=owned&&source_owned&&from->domain==domain;
 bool credentials=owned&&to->passcred;
 bool timestamp=owned&&to->timestamp&&receiver->so_type==SOCK_DGRAM;
 lck_spin_unlock(&rd_sock_lock);
 if((owned||source_owned)&&!permitted)return EACCES;
 if(credentials){
  /* Cross-personality/domain credential translation is not qualified. */
  if(!sender||!(os_atomic_load(&sender->p_ladvflag,relaxed)&P_RDXNU_LINUX)||rd_linux_domain_id(sender)!=domain)return ENOTSUP;
  struct rd_sock_cred cred={rd_linux_pid_public(sender,proc_getpid(sender)),kauth_getruid(),kauth_getrgid()};
  struct mbuf *message=sbcreatecontrol((caddr_t)&cred,sizeof(cred),SCM_CREDS,SOL_SOCKET);
  if(!message)return ENOBUFS;
  message->m_next=*control;*control=message;
 }
 if(timestamp){
  struct timespec time;
  nanotime(&time);
  struct mbuf *message=sbcreatecontrol((caddr_t)&time,sizeof(time),RD_SCM_PACKET_TIME,SOL_SOCKET);
  if(!message)return ENOBUFS;
  message->m_next=*control;*control=message;
 }
 return 0;
}
static int rd_sock_prepare(proc_t p,int family,uint32_t type,int protocol,struct fileproc **out_fp,int *out_fd,struct rd_sock **out_socket)
{
 int native_family=rd_sock_native_family(family);
 if(native_family==AF_UNSPEC)return EAFNOSUPPORT;
 if(type&~0x8080fU)return EINVAL;
 int native_type=(type&15)==1?SOCK_STREAM:(type&15)==2?SOCK_DGRAM:0;
 if(native_family==AF_UNIX&&(type&15)==5)native_type=SOCK_SEQPACKET;
 if((type&15)==3&&(native_family==AF_INET||native_family==AF_INET6)){
  if(protocol!=(native_family==AF_INET?IPPROTO_ICMP:IPPROTO_ICMPV6))return EPROTONOSUPPORT;
  if(!rd_linux_cap_authorize(kauth_cred_get(),RDXNU_CAP_NET_RAW))return EPERM;
  native_type=SOCK_RAW;
 }
 if(!native_type)return EPROTONOSUPPORT;
 if(native_family==AF_UNIX){
  if(protocol)return EPROTONOSUPPORT;
 }else if(native_type!=SOCK_RAW && protocol && protocol!=(native_type==SOCK_STREAM?IPPROTO_TCP:IPPROTO_UDP)){
  return EPROTONOSUPPORT;
 }
#if CONFIG_MACF_SOCKET_SUBSET
 int check=mac_socket_check_create(kauth_cred_get(),native_family,native_type,protocol);if(check)return check;
#endif
 struct rd_sock *s=kalloc_type(struct rd_sock,Z_WAITOK|Z_ZERO);if(!s)return ENOMEM;
 struct fileproc *fp=NULL;int fd=-1;struct socket *so=NULL;
 int error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
 if(error){kfree_type(struct rd_sock,s);return error;}
 error=socreate(native_family,&so,native_type,protocol);
 if(error){fp_free(p,fd,fp);kfree_type(struct rd_sock,s);return error;}
 if ((native_family==AF_INET || native_family==AF_INET6) && native_type!=SOCK_RAW) {
  struct rd_linux_domain *domain=rd_linux_domain_hold(p);
  uint64_t generation;
  ifnet_t interface=rd_linux_domain_network_interface(domain,&generation);
  if (interface) {
   socket_lock(so,1);
   struct inpcb *pcb=sotoinpcb(so);
   pcb->inp_rdxnu_route_ifindex=ifnet_index(interface);
   pcb->inp_rdxnu_route_generation=generation;
   socket_unlock(so,1);
  }
  rd_linux_domain_release(domain);
 }
 s->ops=socketops;s->ops.fo_close=rd_sock_close;s->ops.fo_ioctl=rd_sock_ioctl;s->ops.fo_kqfilter=rd_linux_socket_state_kqfilter;s->socket=so;s->domain=rd_linux_domain_id(p);s->file_owned=true;s->own=rd_sock_current_identity(p);
 fp->fp_glob->fg_ops=&s->ops;fp->fp_glob->fg_flag=FREAD|FWRITE;fp_set_data(fp,so);
 if(type&0x80000)fp->fp_flags|=FP_CLOEXEC;
 if(type&0x800){fp->fp_glob->fg_flag|=FNONBLOCK;socket_lock(so,1);so->so_state|=SS_NBIO;socket_unlock(so,1);}
 *out_fp=fp;*out_fd=fd;*out_socket=s;return 0;
}
static void rd_sock_register(struct rd_sock *s)
{
 unsigned bucket=rd_sock_hash(s->socket);lck_spin_lock(&rd_sock_lock);s->next=rd_socks[bucket];rd_socks[bucket]=s;lck_spin_unlock(&rd_sock_lock);
 os_atomic_inc(&rd_sock_live,relaxed);
}
static void rd_sock_abort(proc_t p,struct fileproc *fp,int fd,struct rd_sock *s)
{
 /* Still reserved and unpublished: fp_free does not call fo_close. */
 fp_free(p,fd,fp);(void)soclose(s->socket);kfree_type(struct rd_sock,s);
}
static int rd_sock_create(proc_t p,int family,uint32_t type,int protocol,int *result)
{
 struct fileproc *fp=NULL;struct rd_sock *s=NULL;int fd=-1;
 int error=rd_sock_prepare(p,family,type,protocol,&fp,&fd,&s);if(error)return error;
 rd_sock_register(s);proc_fdlock(p);procfdtbl_releasefd(p,fd,NULL);fp_drop(p,fd,fp,1);proc_fdunlock(p);*result=fd;return 0;
}
static int rd_sock_pair(proc_t p,int family,uint32_t type,int protocol,user_addr_t address)
{
 if(family!=1)return rd_sock_native_family(family)==AF_UNSPEC?EAFNOSUPPORT:ENOTSUP;
 struct fileproc *fp[2]={NULL,NULL};struct rd_sock *s[2]={NULL,NULL};int fds[2]={-1,-1};
 int error=rd_sock_prepare(p,family,type,protocol,&fp[0],&fds[0],&s[0]);if(error)return error;
 error=rd_sock_prepare(p,family,type,protocol,&fp[1],&fds[1],&s[1]);if(error)goto bad;
 error=soconnect2(s[0]->socket,s[1]->socket);if(!error&&(type&15)==2)error=soconnect2(s[1]->socket,s[0]->socket);
 if(!error){s[0]->peer=s[1]->own;s[1]->peer=s[0]->own;s[0]->peer_valid=s[1]->peer_valid=true;}
 if(!error)error=copyout(fds,address,sizeof(fds));if(error)goto bad;
 rd_sock_register(s[0]);rd_sock_register(s[1]);
 /* Both endpoints, their descriptor flags and native connection are complete
  * before either becomes visible in the caller's descriptor table. */
 proc_fdlock(p);for(unsigned i=0;i<2;i++){procfdtbl_releasefd(p,fds[i],NULL);fp_drop(p,fds[i],fp[i],1);}proc_fdunlock(p);return 0;
bad:
 for(unsigned i=0;i<2;i++)if(fp[i])rd_sock_abort(p,fp[i],fds[i],s[i]);return error;
}
struct rd_sock_address {uint8_t length,family;unsigned char path[108];};
static int rd_sock_address(user_addr_t address,uint64_t length,struct rd_sock_address *out)
{
 if(length<2||length>110)return EINVAL;unsigned char bytes[110];if(copyin(address,bytes,(size_t)length))return EFAULT;
 uint16_t family;memcpy(&family,bytes,2);if(family!=1)return EAFNOSUPPORT;
 if(length==2)return ENOTSUP; /* Autobind is a separate, unqualified contract. */
 if(!bytes[2]){bzero(out,sizeof(*out));out->family=AF_UNIX;out->length=(uint8_t)length;memcpy(out->path,bytes+2,(size_t)length-2);return 0;}
 size_t size=strnlen((char *)bytes+2,(size_t)length-2);if(size>=sizeof(((struct sockaddr_un *)0)->sun_path))return ENAMETOOLONG;
 bzero(out,sizeof(*out));out->family=AF_UNIX;out->length=(uint8_t)(size+3);memcpy(out->path,bytes+2,size);return 0;
}
static int rd_sock_name(struct sockaddr *sa,user_addr_t address,user_addr_t length_address)
{
 uint32_t capacity;if(copyin(length_address,&capacity,4))return EFAULT;
 unsigned char bytes[110]={1,0};uint32_t length=2;
 if(sa&&(sa->sa_family==AF_INET||sa->sa_family==AF_INET6)){
  int error=rd_sock_encode_inet_address(sa,bytes,&length);if(error)return error;
 }else if(sa){if(sa->sa_family!=AF_UNIX)return ENOTSUP;struct sockaddr_un *un=(struct sockaddr_un *)sa;
  size_t n=sa->sa_len>2?strnlen(un->sun_path,MIN((size_t)sa->sa_len-2,sizeof(un->sun_path))):0;
  if(sa->sa_len>2&&!((unsigned char *)sa)[2]){if(sa->sa_len>sizeof(bytes))return EIO;length=sa->sa_len;memcpy(bytes+2,(unsigned char *)sa+2,length-2);}
  else if(n){memcpy(bytes+2,un->sun_path,n);length=(uint32_t)n+3;}}
 int error=capacity?copyout(bytes,address,MIN(capacity,length)):0;
 return error?error:copyout(&length,length_address,4);
}
static int rd_sock_flags(uint64_t input,bool receive,int *out)
{
 uint64_t allowed=0x40|0x4000|(receive?(2|0x20|0x40000000):0);
 if(input&~allowed)return ENOTSUP;*out=0;
 if(input&0x40)*out|=MSG_DONTWAIT;if(input&2)*out|=MSG_PEEK;
 if(input&0x4000)*out|=MSG_NOSIGNAL;
 /* Linux MSG_TRUNC requests the full record length from native receive. */
 return 0;
}
struct rd_sock_iov {uint64_t base,length;};
struct rd_sock_msg {uint64_t name;uint32_t namelen,pad;uint64_t iov,iovlen,control,controllen;uint32_t flags,pad2;};
_Static_assert(sizeof(struct rd_sock_msg)==56,"Linux msghdr");
struct rd_sock_mmsg {struct rd_sock_msg message;uint32_t length,pad;};
_Static_assert(sizeof(struct rd_sock_mmsg)==64,"Linux mmsghdr");
static int rd_sock_uio(proc_t p,user_addr_t base,uint64_t count,bool receive,uio_t *out)
{
 (void)p;if(count>1024)return EMSGSIZE;
 uio_t uio=uio_create((int)MAX(count,1),0,UIO_USERSPACE64,receive?UIO_READ:UIO_WRITE);if(!uio)return ENOMEM;
 uint64_t total=0;int error=0;
 for(uint64_t i=0;i<count;i++){struct rd_sock_iov v;if(copyin(base+i*sizeof(v),&v,sizeof(v))){error=EFAULT;break;}
  if(v.length>INT_MAX-total){error=EINVAL;break;}total+=v.length;error=uio_addiov(uio,v.base,v.length);if(error)break;}
 if(error){uio_free(uio);return error;}*out=uio;return 0;
}
static int rd_sock_message_uio(proc_t p,user_addr_t address,bool receive,struct rd_sock_msg *msg,uio_t *uio)
{
 if(copyin(address,msg,sizeof(*msg)))return EFAULT;
 if(msg->controllen>UINT32_MAX)return ENOTSUP;
 return rd_sock_uio(p,msg->iov,msg->iovlen,receive,uio);
}

static struct rd_uevent *rd_netlink_endpoint(struct socket *);
static int rd_netlink_send(proc_t,struct rd_uevent *,uio_t,
    const struct rd_sock_msg *,uint64_t,int64_t *);
static struct rd_packet *rd_packet_endpoint(struct socket *);
static int rd_packet_send(proc_t,struct rd_packet *,uio_t,const struct rd_sock_msg *,uint64_t,int64_t *);

static int rd_sock_send(proc_t p,struct socket *so,uio_t uio,int flags,struct rd_sock_msg *msg,uint64_t address_length,int64_t *result)
{
 struct rd_uevent *netlink=rd_netlink_endpoint(so);
 if(netlink)return rd_netlink_send(p,netlink,uio,msg,address_length,result);
 struct rd_packet *packet=rd_packet_endpoint(so);
 if(packet)return rd_packet_send(p,packet,uio,msg,address_length,result);
 struct sockaddr_storage address;
 struct sockaddr *to=NULL;
 if(msg->name){
  int error=rd_sock_decode_address(so,msg->name,address_length,&address);
  if(error)return error;
  to=(struct sockaddr *)&address;
 }
#if CONFIG_MACF_SOCKET_SUBSET
 int check=mac_socket_check_send(kauth_cred_get(),so,to);
 if(check)return check;
#endif
 struct mbuf *control=NULL;
 int error=SOCK_DOM(so)==AF_UNIX?rd_sock_send_control(msg,&control):rd_inet_send_control(so,msg,&control);
 if(error)return error;
 ssize_t before=uio_resid(uio);
 error=so->so_proto->pr_usrreqs->pru_sosend(so,to,uio,NULL,control,flags);
 *result=before-uio_resid(uio);
 if(*result&&(error==ERESTART||error==EINTR||error==EWOULDBLOCK))error=0;
 if(error==EPIPE&&!(flags&MSG_NOSIGNAL)&&!(so->so_flags&SOF_NOSIGPIPE))psignal(p,SIGPIPE);
 return error;
}

static int rd_sock_send_batch(proc_t p,struct socket *so,user_addr_t address,uint32_t count,uint32_t input_flags,int64_t *result)
{
 if(!count)return 0;
 int flags=0,error=rd_sock_flags(input_flags,false,&flags);
 if(error)return error;
 count=MIN(count,1024U);
 for(uint32_t sent=0;sent<count;sent++){
  struct rd_sock_msg msg;
  uio_t uio=NULL;
  int64_t bytes=0;
  error=rd_sock_message_uio(p,address,false,&msg,&uio);
  if(error)break;
  error=rd_sock_send(p,so,uio,flags,&msg,msg.namelen,&bytes);
  bool partial=uio_resid(uio)!=0;
  uio_free(uio);
  if(error)break;
  uint32_t length=(uint32_t)bytes;
  error=copyout(&length,address+offsetof(struct rd_sock_mmsg,length),sizeof(length));
  if(error)break;
  *result=sent+1;
  if(partial)break;
  address+=sizeof(struct rd_sock_mmsg);
 }
 return *result?0:error;
}

static int rd_sock_receive_name(struct socket *,struct sockaddr *,struct mbuf *,user_addr_t,user_addr_t);
static int rd_packet_receive_name(struct sockaddr *,user_addr_t,user_addr_t);
static bool rd_sock_route_pktinfo(struct socket *);
int rd_soreceive_record(struct socket *,struct sockaddr **,struct uio *,
    struct mbuf **,struct mbuf **,int *,ssize_t *);
static int rd_sock_receive(proc_t p,struct socket *so,uio_t uio,int flags,bool cloexec,bool full_length,struct rd_sock_msg *msg,user_addr_t length_address,user_addr_t message_address,int64_t *result)
{
#if CONFIG_MACF_SOCKET_SUBSET
 int check=mac_socket_check_receive(kauth_cred_get(),so);if(check)return check;
#endif
 struct sockaddr *from=NULL;struct mbuf *control=NULL;ssize_t before=uio_resid(uio);int native_flags=flags;
 bool unix_socket=SOCK_DOM(so)==AF_UNIX;
 /* A byte-only peek does not need Unix control metadata. Leave queued
  * rights untouched for the recvmsg that follows the peek. */
 bool inspect_unix_control=unix_socket&&(!(flags&MSG_PEEK)||message_address);
 struct mbuf **native_control=inspect_unix_control||msg->control?&control:NULL;
 struct rd_sock_recv_scope scope;rd_sock_recv_enter(&scope,cloexec);
 ssize_t record_length=0;
 bool size_record=full_length&&(so->so_proto->pr_flags&PR_ATOMIC);
 int error;
 if(size_record)
  error=rd_soreceive_record(so,&from,uio,NULL,native_control,&native_flags,&record_length);
 else
  error=so->so_proto->pr_usrreqs->pru_soreceive(so,&from,uio,NULL,native_control,&native_flags);
 rd_sock_recv_leave(&scope);
 if(error&&before!=uio_resid(uio)&&(error==ERESTART||error==EINTR||error==EWOULDBLOCK))error=0;
 if(!error){
  *result=size_record?record_length:before-uio_resid(uio);msg->flags=(native_flags&MSG_TRUNC)?0x20:0;msg->controllen=0;
  if(msg->name&&length_address)error=rd_sock_receive_name(so,from,control,msg->name,length_address);
  bool passcred=false;unsigned timestamp=0;
  lck_spin_lock(&rd_sock_lock);
  struct rd_sock *entry=rd_sock_find_locked(so);
  if(entry){passcred=entry->passcred;if(so->so_type==SOCK_DGRAM)timestamp=entry->timestamp;}
  lck_spin_unlock(&rd_sock_lock);
  if(!error){
   if(unix_socket)error=rd_sock_output_controls(p,control,msg,passcred,timestamp,rd_sock_route_pktinfo(so),(flags&MSG_PEEK)!=0);
   else error=rd_inet_output_controls(control,msg);
  }
  if(!error&&message_address&&(copyout(&msg->controllen,message_address+40,8)||copyout(&msg->flags,message_address+48,4)))error=EFAULT;
 }
 if(error&&unix_socket)rd_sock_discard_received(p,control,(flags&MSG_PEEK)!=0);
 if(from)free_sockaddr(from);if(control)m_freem(control);return error;
}

/* Both Linux timeout option versions use the same arm64 timeval layout.
 * XNU owns the timeout and the wait queue for blocking I/O. */
static int rd_sock_timeout(proc_t p, struct socket *so, bool set, const uint64_t a[6])
{
    bool receive = a[2] == 20 || a[2] == 66;
    struct sockopt option = {
        .sopt_dir = set ? SOPT_SET : SOPT_GET,
        .sopt_level = SOL_SOCKET,
        .sopt_name = receive ? SO_RCVTIMEO : SO_SNDTIMEO,
        .sopt_val = a[3],
        .sopt_p = p,
    };
    if (set) {
        struct { int64_t sec, usec; } input;
        if ((uint32_t)a[4] < sizeof(input)) return EINVAL;
        if (copyin(a[3], &input, sizeof(input))) return EFAULT;
        if (input.usec < 0 || input.usec >= 1000000) return EDOM;
        struct user64_timeval timeout = {.tv_sec = input.sec, .tv_usec = (int32_t)input.usec};
        // Linux clamps negative times to an immediate timeout and large times to indefinite.
        if (timeout.tv_sec < 0) {
            timeout.tv_sec = 0;
            timeout.tv_usec = 1;
        } else if (timeout.tv_sec >= INT64_MAX / NSEC_PER_SEC) {
            timeout.tv_sec = 0;
            timeout.tv_usec = 0;
        }
        option.sopt_val = CAST_USER_ADDR_T(&timeout);
        option.sopt_valsize = sizeof(timeout);
        option.sopt_p = kernproc;
        return sosetoptlock(so, &option, 1);
    }

    uint32_t length;
    if (copyin(a[4], &length, sizeof(length))) return EFAULT;
    option.sopt_valsize = length;
    int error = sogetoptlock(so, &option, 1);
    length = (uint32_t)option.sopt_valsize;
    return error ? error : copyout(&length, a[4], sizeof(length));
}

int64_t rd_linux_socket_call(proc_t p,uint64_t nr,const uint64_t a[6])
{
 int error=0,result=0;if(nr==198){error=a[0]==16?rd_uevent_create(p,(uint32_t)a[1],(int)a[2],&result):
  a[0]==17?rd_packet_create(p,(uint32_t)a[1],a[2],&result):
  rd_sock_create(p,(int)a[0],(uint32_t)a[1],(int)a[2],&result);return error?-rd_linux_socket_errno(error):result;}
 if(nr==199){error=rd_sock_pair(p,(int)a[0],(uint32_t)a[1],(int)a[2],a[3]);return error?-rd_linux_socket_errno(error):0;}
 if(nr==242&&(a[3]&~0x80800ULL))return -22;
 if(nr==269&&((uint32_t)a[3]&0x80000000U))return -22;
 struct fileproc *fp=NULL;error=fp_get_ftype(p,(int)a[0],DTYPE_SOCKET,ENOTSOCK,&fp);if(error)return -rd_linux_socket_errno(error);
 struct socket *so=fp_get_data(fp);if(fp->fp_glob->fg_ops->fo_close!=rd_sock_close){fp_drop(p,(int)a[0],fp,0);return -95;}
 struct rd_sock *s=__DECONST(struct rd_sock *,fp->fp_glob->fg_ops);int64_t value=0;
 if(s->packet && rd_packet_call(p,s->packet,nr,a,&error)){
  fp_drop(p,(int)a[0],fp,0);return error?-rd_linux_socket_errno(error):0;
 }
 bool netlink_send=s->uevent&&(nr==206||nr==211||nr==269);
 bool timeout_option=a[1]==RD_SOL_SOCKET&&(a[2]==20||a[2]==21||a[2]==66||a[2]==67);
 if(s->uevent&&nr!=207&&nr!=212&&!netlink_send&&!((nr==208||nr==209)&&a[1]==1&&
     (a[2]==2||a[2]==4||a[2]==7||a[2]==8||a[2]==16||timeout_option))){
  error=rd_uevent_call(p,s->uevent,nr,a);
  fp_drop(p,(int)a[0],fp,0);return error?-rd_linux_socket_errno(error):0;
 }
 if(nr==201){
#if CONFIG_MACF_SOCKET_SUBSET
  error=mac_socket_check_listen(kauth_cred_get(),so);
#endif
  if(!error)error=solisten(so,(int)a[1]);
 }else if(nr==202||nr==242){struct accept_nocancel_args args={.s=(int)a[0],.name=a[1],.anamelen=a[2]};int accepted=-1;
  error=rd_accept_native(p,&args,&accepted,true,nr==242?(uint32_t)a[3]:0);if(!error)value=accepted;
 }else if(nr==200||nr==203){struct sockaddr_storage address;error=rd_sock_decode_address(so,a[1],a[2],&address);
  if(!error&&nr==200&&SOCK_DOM(so)!=AF_UNIX&&so->so_type!=SOCK_RAW){
   in_port_t port=SOCK_DOM(so)==AF_INET?((struct sockaddr_in *)&address)->sin_port:
      ((struct sockaddr_in6 *)&address)->sin6_port;
   if(port&&ntohs(port)<IPPORT_RESERVED&&!rd_linux_cap_authorize(kauth_cred_get(),RDXNU_CAP_NET_BIND_SERVICE))
    error=EACCES;
  }
  if(!error){
#if CONFIG_MACF_SOCKET_SUBSET
   error=nr==200?mac_socket_check_bind(kauth_cred_get(),so,(struct sockaddr *)&address):mac_socket_check_connect(kauth_cred_get(),so,(struct sockaddr *)&address);
#endif
   if(!error)error=nr==200?sobindlock(so,(struct sockaddr *)&address,1):connectit(so,(struct sockaddr *)&address);
  }
 }else if(nr==204||nr==205){struct sockaddr *address=NULL;socket_lock(so,1);error=nr==204?so->so_proto->pr_usrreqs->pru_sockaddr(so,&address):so->so_proto->pr_usrreqs->pru_peeraddr(so,&address);socket_unlock(so,1);
  if(!error)error=rd_sock_name(address,a[1],a[2]);if(address)free_sockaddr(address);
 }else if(nr==208||nr==209){
  int family=SOCK_DOM(so);
  int inet_option=rd_inet_native_option(family,a[1],a[2]);
  if(inet_option)error=rd_inet_option(p,so,nr==208,inet_option,a);
  else if(((family==AF_INET||family==AF_INET6)&&a[1]==RD_SOL_SOCKET&&a[2]==RD_SO_PRIORITY)||
      (family==AF_INET&&a[1]==IPPROTO_IP&&a[2]==RD_IP_FREEBIND&&so->so_type!=SOCK_RAW))
   error=rd_inet_priority_or_freebind(s,so,nr==208,a);
  else if(((family==AF_INET||family==AF_INET6)&&a[1]==RD_SOL_SOCKET&&
      (a[2]==RD_SO_BINDTODEVICE||a[2]==RD_SO_BINDTOIFINDEX))||
      (family==AF_INET&&a[1]==IPPROTO_IP&&a[2]==RD_IP_UNICAST_IF)||
      (family==AF_INET6&&a[1]==IPPROTO_IPV6&&a[2]==RD_IPV6_UNICAST_IF))
   error=rd_inet_ifindex(s,so,nr==208,a);
  else if((a[1]==0&&a[2]==RD_IP_RECVERR&&SOCK_DOM(so)==AF_INET)||
      (a[1]==41&&a[2]==RD_IPV6_RECVERR&&SOCK_DOM(so)==AF_INET6))
   error=rd_udp_error_option(s,nr==208,a);
  else if(a[1]!=1)error=ENOPROTOOPT;
  else if(timeout_option)error=rd_sock_timeout(p,so,nr==208,a);
  else if(nr==209&&a[2]==RD_SO_PEERGROUPS)error=rd_sock_peer_groups(s,a[3],a[4]);
  else if(nr==209&&(a[2]==2||a[2]==17||a[2]==30||a[2]==38||a[2]==39)){
   uint32_t capacity=0;if(copyin(a[4],&capacity,4))error=EFAULT;
   else if(a[2]==17){struct rd_sock_cred cred;bool valid;lck_spin_lock(&rd_sock_lock);cred=s->peer.cred;valid=s->peer_valid;lck_spin_unlock(&rd_sock_lock);
    if(!valid)error=ENOTCONN;else{uint32_t bytes=MIN(capacity,(uint32_t)sizeof(cred));if(bytes)error=copyout(&cred,a[3],bytes);if(!error)error=copyout(&bytes,a[4],4);}
   }else{int answer=0;if(a[2]==2||a[2]==30){socket_lock(so,1);answer=(so->so_options&(a[2]==2?SO_REUSEADDR:SO_ACCEPTCONN))!=0;socket_unlock(so,1);}else if(a[2]==38)answer=so->so_proto->pr_protocol;else if(a[2]==39)answer=rd_sock_linux_family(SOCK_DOM(so));
    uint32_t bytes=MIN(capacity,4U);if(bytes)error=copyout(&answer,a[3],bytes);if(!error)error=copyout(&bytes,a[4],4);
   }
  }
  else if(a[2]==16||a[2]==RD_SO_TIMESTAMP||a[2]==RD_SO_TIMESTAMPNS){int enabled=0;uint32_t length=0;
   if(nr==208){if(a[4]<4)error=EINVAL;else if(copyin(a[3],&enabled,4))error=EFAULT;else{
    lck_spin_lock(&rd_sock_lock);
    if(a[2]==16)s->passcred=enabled!=0;
    else s->timestamp=enabled?(unsigned)a[2]:0;
    lck_spin_unlock(&rd_sock_lock);
   }}
   else if(copyin(a[4],&length,4))error=EFAULT;
   else{lck_spin_lock(&rd_sock_lock);enabled=a[2]==16?s->passcred:s->timestamp==a[2];lck_spin_unlock(&rd_sock_lock);uint32_t copied=MIN(length,4U);error=copied?copyout(&enabled,a[3],copied):0;if(!error)error=copyout(&copied,a[4],4);}
  }else if(nr==209&&a[2]==4){uint32_t length=0;int native_error=0;
   if(copyin(a[4],&length,4))error=EFAULT;
   else{struct sockopt option={.sopt_dir=SOPT_GET,.sopt_level=SOL_SOCKET,.sopt_name=SO_ERROR,.sopt_val=CAST_USER_ADDR_T(&native_error),.sopt_valsize=sizeof(native_error),.sopt_p=kernproc};
    error=sogetoptlock(so,&option,1);
    if(!error){int translated=rd_linux_socket_errno(native_error);uint32_t copied=MIN(length,4U);error=copied?copyout(&translated,a[3],copied):0;if(!error)error=copyout(&copied,a[4],4);}}
  }else{int native=a[2]==2?SO_REUSEADDR:a[2]==3?SO_TYPE:a[2]==4?SO_ERROR:a[2]==7?SO_SNDBUF:a[2]==8?SO_RCVBUF:a[2]==15?SO_REUSEPORT:0;
   if(!native)error=ENOPROTOOPT;
   else{uint32_t length=(uint32_t)a[4];if(nr==209&&copyin(a[4],&length,4))error=EFAULT;
    if(!error){struct sockopt option={.sopt_dir=nr==208?SOPT_SET:SOPT_GET,.sopt_level=SOL_SOCKET,.sopt_name=native,.sopt_val=a[3],.sopt_valsize=length,.sopt_p=p};
     error=nr==208?sosetoptlock(so,&option,1):sogetoptlock(so,&option,1);if(!error&&nr==209){length=(uint32_t)option.sopt_valsize;error=copyout(&length,a[4],4);}}
   }
  }
 }else if(nr==269){
  error=rd_sock_send_batch(p,so,a[1],(uint32_t)a[2],(uint32_t)a[3],&value);
 }else if(nr==206||nr==207||nr==211||nr==212){
  bool receive=nr==207||nr==212,message=nr==211||nr==212;struct rd_sock_msg msg={0};uio_t uio=NULL;int flags=0;
  uint64_t input_flags=message?a[2]:a[3];
  bool error_queue=nr==212&&(input_flags&RD_MSG_ERRQUEUE);
  error=rd_sock_flags(error_queue?input_flags&~(uint64_t)RD_MSG_ERRQUEUE:input_flags,receive,&flags);
  if(!error&&message)error=rd_sock_message_uio(p,a[1],receive,&msg,&uio);
  if(!error&&!message){if(a[2]>INT_MAX)error=EINVAL;else{uio=uio_create(1,0,UIO_USERSPACE64,receive?UIO_READ:UIO_WRITE);if(!uio)error=ENOMEM;else error=uio_addiov(uio,a[1],a[2]);}msg.name=a[4];}
  if(!error&&error_queue){
   error=SOCK_DOM(so)==AF_UNIX?ENOTSUP:rd_udp_error_receive(s,uio,&msg,a[1],(input_flags&0x20)!=0,&value);
  }else if(!error&&receive){
   msg.pad2=(uint32_t)msg.controllen;
   error=rd_sock_receive(p,so,uio,flags,message&&(a[2]&0x40000000),
       ((message?a[2]:a[3])&0x20)!=0,&msg,message?a[1]+8:a[5],message?a[1]:0,&value);
  }else if(!error)error=rd_sock_send(p,so,uio,flags,&msg,message?msg.namelen:a[5],&value);
  if(uio)uio_free(uio);
 }else if(nr==210){if(a[1]>2)error=EINVAL;else error=soshutdown(so,(int)a[1]);}
 else error=ENOSYS;
 fp_drop(p,(int)a[0],fp,0);return error?-rd_linux_socket_errno(error):value;
}
