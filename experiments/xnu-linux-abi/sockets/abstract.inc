/* Linux abstract names share XNU's Unix socket PCB and connection queues.
 * unp_connect_lock protects name publication and lookup, as it does pathname
 * listener lookup. Always drop the socket lock before acquiring it. Entries
 * own no socket reference: unp_detach removes them under that same lock before
 * freeing the PCB. Accepted sockets inherit an address, never its binding. */
bool rd_linux_socket_domain(struct socket *,uint64_t *);
struct rd_abstract {
 struct rd_abstract *next;struct socket *socket;uint64_t domain;
 uint8_t length;unsigned char name[108];
};
static struct rd_abstract *rd_abstract_names;
uint32_t rd_linux_abstract_live;
static bool rd_abstract_address(struct sockaddr *sa)
{return sa->sa_family==AF_UNIX&&sa->sa_len>2&&((unsigned char *)sa)[2]==0;}
static struct rd_abstract *rd_abstract_find(uint64_t domain,int type,struct sockaddr *sa)
{
 for(struct rd_abstract *n=rd_abstract_names;n;n=n->next)
  if(n->domain==domain&&n->socket->so_type==type&&n->length==sa->sa_len-2&&
     !memcmp(n->name,(unsigned char *)sa+2,n->length))return n;
 return NULL;
}
static int rd_abstract_bind(struct socket *so,struct sockaddr *sa,uint64_t domain)
{
 socket_unlock(so,0);
 struct rd_abstract *entry=kalloc_type(struct rd_abstract,Z_WAITOK|Z_ZERO);
 struct sockaddr *copy=dup_sockaddr(sa,1);
 lck_mtx_lock(&unp_connect_lock);socket_lock(so,0);
 struct unpcb *unp=sotounpcb(so);int error=0;
 if(!entry||!copy)error=ENOMEM;
 else if(!unp||unp->unp_addr||unp->unp_vnode)error=EINVAL;
 else if((so->so_state&(SS_CANTRCVMORE|SS_CANTSENDMORE))==(SS_CANTRCVMORE|SS_CANTSENDMORE))error=EINVAL;
 else if(rd_abstract_find(domain,so->so_type,sa))error=EADDRINUSE;
 else{
  entry->socket=so;entry->domain=domain;entry->length=sa->sa_len-2;
  memcpy(entry->name,(unsigned char *)sa+2,entry->length);
  entry->next=rd_abstract_names;rd_abstract_names=entry;entry=NULL;
  unp->unp_addr=SUN(copy);copy=NULL;os_atomic_inc(&rd_linux_abstract_live,relaxed);
 }
 lck_mtx_unlock(&unp_connect_lock);
 if(copy)free_sockaddr(copy);if(entry)kfree_type(struct rd_abstract,entry);return error;
}
static void rd_abstract_detach(struct socket *so)
{
 socket_unlock(so,0);lck_mtx_lock(&unp_connect_lock);socket_lock(so,0);
 struct rd_abstract **link=&rd_abstract_names,*entry=NULL;
 while(*link&&(*link)->socket!=so)link=&(*link)->next;
 if(*link){entry=*link;*link=entry->next;os_atomic_dec(&rd_linux_abstract_live,relaxed);}
 lck_mtx_unlock(&unp_connect_lock);if(entry)kfree_type(struct rd_abstract,entry);
}
/* Queue queries walk the native receive mbufs; ancillary bytes are not user
 * payload. Native lock ordering retains the peer across simultaneous close. */
int rd_linux_unix_queue(struct socket *so,u_long command,caddr_t data)
{
 socket_lock(so,1);struct socket *receiver=so;int count=0;
 if(command==TIOCOUTQ){
  struct unpcb *unp=sotounpcb(so);
  if(unp&&unp->unp_conn){receiver=unp->unp_conn->unp_socket;if(receiver!=so)unp_get_locks_in_order(so,receiver);}
  else receiver=NULL;
 }
 if(receiver){
  for(struct mbuf *record=receiver->so_rcv.sb_mb;record;record=record->m_nextpkt){
   for(struct mbuf *m=record;m;m=m->m_next)if(m->m_type!=MT_CONTROL&&m->m_type!=MT_SONAME)count+=m->m_len;
   if(so->so_type==SOCK_DGRAM)break;
  }
  if(receiver!=so)socket_unlock(receiver,1);
 }
 socket_unlock(so,1);memcpy(data,&count,sizeof(count));return 0;
}
