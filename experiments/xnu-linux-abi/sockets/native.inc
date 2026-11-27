/* Linux AF_UNIX datagrams over native socket/fileglob/uio/sockbuf lifetimes. */
#include "rdxnu_linux_state.h"
#include <sys/un.h>
int rd_linux_socket_errno(int);
static LCK_GRP_DECLARE(rd_sock_group,"rd_linux_socket");
static LCK_SPIN_DECLARE(rd_sock_lock,&rd_sock_group);
struct rd_sock {struct fileops ops;struct rd_sock *next;struct socket *socket;uint64_t domain;bool passcred;};
#define RD_SOCK_BUCKETS 256
static struct rd_sock *rd_socks[RD_SOCK_BUCKETS];
static uint32_t rd_sock_live;
SYSCTL_UINT(_kern,OID_AUTO,rdxnu_socket_live,CTLFLAG_RD|CTLFLAG_LOCKED,&rd_sock_live,0,"Live Linux socket objects");
static unsigned rd_sock_hash(struct socket *so){return ((uintptr_t)so>>5)&(RD_SOCK_BUCKETS-1);}
static int rd_sock_close(struct fileglob *fg,vfs_context_t ctx)
{
 struct rd_sock *s=__DECONST(struct rd_sock *,fg->fg_ops);unsigned bucket=rd_sock_hash(s->socket);
 lck_spin_lock(&rd_sock_lock);struct rd_sock **link=&rd_socks[bucket];while(*link&&*link!=s)link=&(*link)->next;
 if(*link)*link=s->next;lck_spin_unlock(&rd_sock_lock);
 fg->fg_ops=&socketops;int error=socketops.fo_close(fg,ctx);kfree_type(struct rd_sock,s);os_atomic_dec(&rd_sock_live,relaxed);return error;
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
 * Credentials are stamped at send time, never recovered from sender pathnames. */
int rd_linux_socket_credentials(struct socket *receiver,proc_t sender,struct mbuf **control)
{
 bool owned=false,wanted=false;uint64_t domain=0;lck_spin_lock(&rd_sock_lock);
 for(struct rd_sock *s=rd_socks[rd_sock_hash(receiver)];s;s=s->next)if(s->socket==receiver){owned=true;wanted=s->passcred;domain=s->domain;break;}
 lck_spin_unlock(&rd_sock_lock);if(owned&&*control)return ENOTSUP;if(!wanted)return 0;
 /* Cross-personality/domain credential translation is not qualified. */
 if(!sender||!(os_atomic_load(&sender->p_ladvflag,relaxed)&P_RDXNU_LINUX)||rd_linux_domain_id(sender)!=domain)return ENOTSUP;
 struct {int32_t pid;uint32_t uid,gid;} cred={rd_linux_pid_public(sender,proc_getpid(sender)),kauth_getruid(),kauth_getrgid()};
 struct mbuf *message=sbcreatecontrol((caddr_t)&cred,sizeof(cred),SCM_CREDS,SOL_SOCKET);if(!message)return ENOBUFS;
 message->m_next=*control;*control=message;return 0;
}
static int rd_sock_prepare(proc_t p,int family,uint32_t type,int protocol,struct fileproc **out_fp,int *out_fd,struct rd_sock **out_socket)
{
 if(family!=1)return EAFNOSUPPORT;
 if(type&~0x8080fU)return EINVAL;
 if((type&15)!=2)return EPROTONOSUPPORT;
 if(protocol)return EPROTONOSUPPORT;
#if CONFIG_MACF_SOCKET_SUBSET
 int check=mac_socket_check_create(kauth_cred_get(),AF_UNIX,SOCK_DGRAM,0);if(check)return check;
#endif
 struct rd_sock *s=kalloc_type(struct rd_sock,Z_WAITOK|Z_ZERO);if(!s)return ENOMEM;
 struct fileproc *fp=NULL;int fd=-1;struct socket *so=NULL;
 int error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
 if(error){kfree_type(struct rd_sock,s);return error;}
 error=socreate(AF_UNIX,&so,SOCK_DGRAM,0);
 if(error){fp_free(p,fd,fp);kfree_type(struct rd_sock,s);return error;}
 s->ops=socketops;s->ops.fo_close=rd_sock_close;s->socket=so;s->domain=rd_linux_domain_id(p);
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
 struct fileproc *fp[2]={NULL,NULL};struct rd_sock *s[2]={NULL,NULL};int fds[2]={-1,-1};
 int error=rd_sock_prepare(p,family,type,protocol,&fp[0],&fds[0],&s[0]);if(error)return error;
 error=rd_sock_prepare(p,family,type,protocol,&fp[1],&fds[1],&s[1]);if(error)goto bad;
 error=soconnect2(s[0]->socket,s[1]->socket);if(!error)error=soconnect2(s[1]->socket,s[0]->socket);
 if(!error)error=copyout(fds,address,sizeof(fds));if(error)goto bad;
 rd_sock_register(s[0]);rd_sock_register(s[1]);
 /* Both endpoints, their descriptor flags and native connection are complete
  * before either becomes visible in the caller's descriptor table. */
 proc_fdlock(p);for(unsigned i=0;i<2;i++){procfdtbl_releasefd(p,fds[i],NULL);fp_drop(p,fds[i],fp[i],1);}proc_fdunlock(p);return 0;
bad:
 for(unsigned i=0;i<2;i++)if(fp[i])rd_sock_abort(p,fp[i],fds[i],s[i]);return error;
}
static int rd_sock_address(user_addr_t address,uint64_t length,struct sockaddr_un *out)
{
 if(length<2||length>110)return EINVAL;unsigned char bytes[110];if(copyin(address,bytes,(size_t)length))return EFAULT;
 uint16_t family;memcpy(&family,bytes,2);if(family!=1)return EAFNOSUPPORT;
 if(length==2||!bytes[2])return ENOTSUP; /* Linux abstract names need a native namespace backend. */
 size_t size=strnlen((char *)bytes+2,(size_t)length-2);if(size>=sizeof(out->sun_path))return ENAMETOOLONG;
 bzero(out,sizeof(*out));out->sun_family=AF_UNIX;out->sun_len=(uint8_t)(size+3);memcpy(out->sun_path,bytes+2,size);return 0;
}
static int rd_sock_name(struct sockaddr *sa,user_addr_t address,user_addr_t length_address)
{
 uint32_t capacity;if(copyin(length_address,&capacity,4))return EFAULT;
 unsigned char bytes[110]={1,0};uint32_t length=2;
 if(sa){if(sa->sa_family!=AF_UNIX)return ENOTSUP;struct sockaddr_un *un=(struct sockaddr_un *)sa;
  size_t n=sa->sa_len>2?strnlen(un->sun_path,MIN((size_t)sa->sa_len-2,sizeof(un->sun_path))):0;
  if(n){memcpy(bytes+2,un->sun_path,n);length=(uint32_t)n+3;}}
 int error=capacity?copyout(bytes,address,MIN(capacity,length)):0;
 return error?error:copyout(&length,length_address,4);
}
static int rd_sock_flags(uint64_t input,bool receive,int *out)
{
 uint64_t allowed=0x40|0x4000|(receive?(2|0x20|0x40000000):0);
 if(input&~allowed)return ENOTSUP;*out=0;
 if(input&0x40)*out|=MSG_DONTWAIT;if(input&2)*out|=MSG_PEEK;
 if(input&0x4000)*out|=MSG_NOSIGNAL;
 /* MSG_TRUNC return-length semantics handled after native receive. */
 return 0;
}
struct rd_sock_iov {uint64_t base,length;};
struct rd_sock_msg {uint64_t name;uint32_t namelen,pad;uint64_t iov,iovlen,control,controllen;uint32_t flags,pad2;};
_Static_assert(sizeof(struct rd_sock_msg)==56,"Linux msghdr");
static int rd_sock_uio(proc_t p,user_addr_t base,uint64_t count,bool receive,uio_t *out)
{
 (void)p;if(count>1024)return EMSGSIZE;
 uio_t uio=uio_create((int)MAX(count,1),0,UIO_USERSPACE64,receive?UIO_READ:UIO_WRITE);if(!uio)return ENOMEM;
 uint64_t total=0;int error=0;
 for(uint64_t i=0;i<count;i++){struct rd_sock_iov v;if(copyin(base+i*sizeof(v),&v,sizeof(v))){error=EFAULT;break;}
  if(v.length>INT_MAX-total){error=EINVAL;break;}total+=v.length;error=uio_addiov(uio,v.base,v.length);if(error)break;}
 if(error){uio_free(uio);return error;}*out=uio;return 0;
}
static int rd_sock_receive(proc_t p,struct socket *so,uio_t uio,int flags,struct rd_sock_msg *msg,user_addr_t length_address,int64_t *result)
{
#if CONFIG_MACF_SOCKET_SUBSET
 int check=mac_socket_check_receive(kauth_cred_get(),so);if(check)return check;
#endif
 struct sockaddr *from=NULL;struct mbuf *control=NULL;ssize_t before=uio_resid(uio);int native_flags=flags;
 int error=so->so_proto->pr_usrreqs->pru_soreceive(so,&from,uio,NULL,&control,&native_flags);
 if(error&&before!=uio_resid(uio)&&(error==ERESTART||error==EINTR||error==EWOULDBLOCK))error=0;
 if(!error){*result=before-uio_resid(uio);msg->flags=0;msg->controllen=0;
  if(native_flags&MSG_TRUNC)msg->flags|=0x20;
  if(msg->name&&length_address)error=rd_sock_name(from,msg->name,length_address);
  /* Kernel-stamped credentials are the only accepted control in this batch. */
  bool passcred=false;lck_spin_lock(&rd_sock_lock);
  for(struct rd_sock *entry=rd_socks[rd_sock_hash(so)];entry;entry=entry->next)if(entry->socket==so){passcred=entry->passcred;break;}
  lck_spin_unlock(&rd_sock_lock);
  for(struct mbuf *m=passcred?control:NULL;!error&&m;m=m->m_next){
   if(m->m_len<(int)sizeof(struct cmsghdr)){error=EIO;break;}
   struct cmsghdr *c=mtod(m,struct cmsghdr *);
   if(c->cmsg_level!=SOL_SOCKET||c->cmsg_type!=SCM_CREDS||c->cmsg_len!=CMSG_LEN(12)){error=ENOTSUP;break;}
   struct {uint64_t length;int32_t level,type;unsigned char payload[12],padding[4];} output={.length=28,.level=1,.type=2};memcpy(output.payload,CMSG_DATA(c),12);
   /* Capacity is passed separately through pad2; output never exceeds it. */
   uint32_t available=msg->pad2;size_t bytes=available<16?0:MIN((size_t)available,sizeof(output));
   output.length=MIN((size_t)available,28U);
   if(bytes&&msg->control)error=copyout(&output,msg->control,bytes);
   if(bytes<28||!msg->control)msg->flags|=8;
   msg->controllen=msg->control?bytes:0;
  }
 }
 if(from)free_sockaddr(from);if(control)m_freem(control);return error;
}
int64_t rd_linux_socket_call(proc_t p,uint64_t nr,const uint64_t a[6])
{
 int error=0,result=0;if(nr==198){error=rd_sock_create(p,(int)a[0],(uint32_t)a[1],(int)a[2],&result);return error?-rd_linux_socket_errno(error):result;}
 if(nr==199){error=rd_sock_pair(p,(int)a[0],(uint32_t)a[1],(int)a[2],a[3]);return error?-rd_linux_socket_errno(error):0;}
 if(nr==201||nr==202)return -95;
 struct fileproc *fp=NULL;error=fp_get_ftype(p,(int)a[0],DTYPE_SOCKET,ENOTSOCK,&fp);if(error)return -rd_linux_socket_errno(error);
 struct socket *so=fp_get_data(fp);if(fp->fp_glob->fg_ops->fo_close!=rd_sock_close){fp_drop(p,(int)a[0],fp,0);return -95;}
 struct rd_sock *s=__DECONST(struct rd_sock *,fp->fp_glob->fg_ops);int64_t value=0;
 if(nr==200||nr==203){struct sockaddr_un address;error=rd_sock_address(a[1],a[2],&address);
  if(!error){
#if CONFIG_MACF_SOCKET_SUBSET
   error=nr==200?mac_socket_check_bind(kauth_cred_get(),so,(struct sockaddr *)&address):mac_socket_check_connect(kauth_cred_get(),so,(struct sockaddr *)&address);
#endif
   if(!error)error=nr==200?sobindlock(so,(struct sockaddr *)&address,1):connectit(so,(struct sockaddr *)&address);
  }
 }else if(nr==204||nr==205){struct sockaddr *address=NULL;socket_lock(so,1);error=nr==204?so->so_proto->pr_usrreqs->pru_sockaddr(so,&address):so->so_proto->pr_usrreqs->pru_peeraddr(so,&address);socket_unlock(so,1);
  if(!error)error=rd_sock_name(address,a[1],a[2]);if(address)free_sockaddr(address);
 }else if(nr==208||nr==209){
  if(a[1]!=1)error=ENOPROTOOPT;
  else if(a[2]==16){int enabled=0;uint32_t length=0;
   if(nr==208){if(a[4]<4)error=EINVAL;else if(copyin(a[3],&enabled,4))error=EFAULT;else{lck_spin_lock(&rd_sock_lock);s->passcred=enabled!=0;lck_spin_unlock(&rd_sock_lock);}}
   else if(copyin(a[4],&length,4))error=EFAULT;
   else{lck_spin_lock(&rd_sock_lock);enabled=s->passcred;lck_spin_unlock(&rd_sock_lock);uint32_t copied=MIN(length,4U);error=copied?copyout(&enabled,a[3],copied):0;if(!error)error=copyout(&copied,a[4],4);}
  }else if(nr==209&&a[2]==4){uint32_t length=0;int native_error=0;
   if(copyin(a[4],&length,4))error=EFAULT;
   else{struct sockopt option={.sopt_dir=SOPT_GET,.sopt_level=SOL_SOCKET,.sopt_name=SO_ERROR,.sopt_val=CAST_USER_ADDR_T(&native_error),.sopt_valsize=sizeof(native_error),.sopt_p=NULL};
    error=sogetoptlock(so,&option,1);
    if(!error){int translated=rd_linux_socket_errno(native_error);uint32_t copied=MIN(length,4U);error=copied?copyout(&translated,a[3],copied):0;if(!error)error=copyout(&copied,a[4],4);}}
  }else{int native=a[2]==3?SO_TYPE:a[2]==4?SO_ERROR:a[2]==7?SO_SNDBUF:a[2]==8?SO_RCVBUF:0;
   if(!native)error=ENOPROTOOPT;
   else{uint32_t length=(uint32_t)a[4];if(nr==209&&copyin(a[4],&length,4))error=EFAULT;
    if(!error){struct sockopt option={.sopt_dir=nr==208?SOPT_SET:SOPT_GET,.sopt_level=SOL_SOCKET,.sopt_name=native,.sopt_val=a[3],.sopt_valsize=length,.sopt_p=p};
     error=nr==208?sosetoptlock(so,&option,1):sogetoptlock(so,&option,1);if(!error&&nr==209){length=(uint32_t)option.sopt_valsize;error=copyout(&length,a[4],4);}}
   }
  }
 }else if(nr==206||nr==207||nr==211||nr==212){
  bool receive=nr==207||nr==212,message=nr==211||nr==212;struct rd_sock_msg msg={0};uio_t uio=NULL;int flags=0;
  error=rd_sock_flags(message?a[2]:a[3],receive,&flags);
  if(!error&&message){if(copyin(a[1],&msg,sizeof(msg)))error=EFAULT;else if(msg.controllen>UINT32_MAX)error=ENOTSUP;else if(!receive&&msg.controllen)error=ENOTSUP;else error=rd_sock_uio(p,msg.iov,msg.iovlen,receive,&uio);}
  if(!error&&!message){if(a[2]>INT_MAX)error=EINVAL;else{uio=uio_create(1,0,UIO_USERSPACE64,receive?UIO_READ:UIO_WRITE);if(!uio)error=ENOMEM;else error=uio_addiov(uio,a[1],a[2]);}msg.name=a[4];}
  if(!error&&receive){
   /* Native soreceive does not expose original datagram length after truncation. */
   if((message?a[2]:a[3])&0x20)error=ENOTSUP;
   else{msg.pad2=(uint32_t)msg.controllen;error=rd_sock_receive(p,so,uio,flags,&msg,message?a[1]+8:a[5],&value);
    if(!error&&message){if(copyout(&msg.controllen,a[1]+40,8)||copyout(&msg.flags,a[1]+48,4))error=EFAULT;}}
  }else if(!error){struct sockaddr_un address,*to=NULL;if(msg.name){error=rd_sock_address(msg.name,message?msg.namelen:a[5],&address);to=&address;}
   if(!error){
#if CONFIG_MACF_SOCKET_SUBSET
    error=mac_socket_check_send(kauth_cred_get(),so,(struct sockaddr *)to);
#endif
    if(!error){ssize_t before=uio_resid(uio);error=so->so_proto->pr_usrreqs->pru_sosend(so,(struct sockaddr *)to,uio,NULL,NULL,flags);
     if(error&&before!=uio_resid(uio)&&(error==ERESTART||error==EINTR||error==EWOULDBLOCK))error=0;
     if(error==EPIPE&&!(flags&MSG_NOSIGNAL)&&!(so->so_flags&SOF_NOSIGPIPE))psignal(p,SIGPIPE);value=before-uio_resid(uio);}
   }
  }
  if(uio)uio_free(uio);
 }else if(nr==210){if(a[1]>2)error=EINVAL;else error=soshutdown(so,(int)a[1]);}
 else error=ENOSYS;
 fp_drop(p,(int)a[0],fp,0);return error?-rd_linux_socket_errno(error):value;
}
