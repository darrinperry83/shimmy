/* Connection metadata is captured at the native listen/connect boundary.
 * Pending accepted sockets own their sidecar until accept or native detach;
 * no pointer to an exiting peer process is retained. */
int rd_linux_socket_listen_cred(struct socket *so,proc_t p)
{
 lck_spin_lock(&rd_sock_lock);bool owned=rd_sock_find_locked(so)!=NULL;lck_spin_unlock(&rd_sock_lock);
 if(!owned)return 0;if(!p)return EACCES;
 struct rd_sock_identity identity=rd_sock_current_identity(p);uint64_t domain=rd_linux_domain_id(p);int error=0;
 lck_spin_lock(&rd_sock_lock);struct rd_sock *s=rd_sock_find_locked(so);
 if(s){if(s->domain!=domain)error=EACCES;else s->own=identity;}
 lck_spin_unlock(&rd_sock_lock);return error;
}
int rd_linux_socket_stream_connect(struct socket *client,struct socket *listener,struct socket *accepted,proc_t p)
{
 lck_spin_lock(&rd_sock_lock);bool owned=rd_sock_find_locked(client)!=NULL||rd_sock_find_locked(listener)!=NULL;lck_spin_unlock(&rd_sock_lock);
 if(!owned)return 0;if(!p)return EACCES;
 struct rd_sock_identity identity=rd_sock_current_identity(p);uint64_t domain=rd_linux_domain_id(p);
 /* Native Unix socket locks are held: allocation must not wait. */
 struct rd_sock *pending=kalloc_type(struct rd_sock,Z_NOWAIT|Z_ZERO);
 lck_spin_lock(&rd_sock_lock);struct rd_sock *c=rd_sock_find_locked(client),*l=rd_sock_find_locked(listener);
 int error=0;
 if(c||l){
  if(!c||!l||c->domain!=domain||l->domain!=domain)error=EACCES;
  else if(!pending)error=ENOMEM;
  else{
   pending->ops=socketops;pending->ops.fo_close=rd_sock_close;pending->ops.fo_ioctl=rd_sock_ioctl;pending->ops.fo_kqfilter=rd_linux_socket_state_kqfilter;pending->socket=accepted;pending->domain=domain;
   pending->own=l->own;pending->peer=identity;pending->peer_valid=true;
   unsigned bucket=rd_sock_hash(accepted);pending->next=rd_socks[bucket];rd_socks[bucket]=pending;os_atomic_inc(&rd_sock_live,relaxed);
   c->peer=l->own;c->peer_valid=true;pending=NULL;
  }
 }
 lck_spin_unlock(&rd_sock_lock);if(pending)kfree_type(struct rd_sock,pending);return error;
}
void rd_linux_socket_pending_detach(struct socket *so)
{
 struct rd_sock *pending=NULL;lck_spin_lock(&rd_sock_lock);
 struct rd_sock **link=&rd_socks[rd_sock_hash(so)];while(*link&&(*link)->socket!=so)link=&(*link)->next;
 if(*link&&!(*link)->file_owned){pending=*link;*link=pending->next;}
 lck_spin_unlock(&rd_sock_lock);
 if(pending){kfree_type(struct rd_sock,pending);os_atomic_dec(&rd_sock_live,relaxed);}
}
static int rd_sock_adopt(struct fileproc *fp,uint32_t flags)
{
 struct socket *so=fp_get_data(fp);int error=0;
 if(SOCK_DOM(so)==AF_INET||SOCK_DOM(so)==AF_INET6){
  struct rd_sock *entry=kalloc_type(struct rd_sock,Z_WAITOK|Z_ZERO);
  if(!entry)return ENOMEM;
  entry->socket=so;entry->domain=rd_linux_domain_id(current_proc());
  entry->ops=socketops;entry->ops.fo_close=rd_sock_close;
  entry->ops.fo_ioctl=rd_sock_ioctl;entry->ops.fo_kqfilter=rd_linux_socket_state_kqfilter;
  rd_sock_register(entry);
 }
 lck_spin_lock(&rd_sock_lock);struct rd_sock *s=rd_sock_find_locked(so);
 if(!s||s->file_owned)error=EACCES;
 else{s->file_owned=true;fp->fp_glob->fg_ops=&s->ops;}
 lck_spin_unlock(&rd_sock_lock);
 if(error)return error;
 /* Linux accept does not inherit the listener's descriptor flags. This is
  * called before native descriptor publication and socket-state syncing. */
 fp->fp_glob->fg_flag=FREAD|FWRITE|((flags&0x800)?FNONBLOCK:0);
 fp->fp_flags=(fp->fp_flags&~FP_CLOEXEC)|((flags&0x80000)?FP_CLOEXEC:0);
 return 0;
}
/* A stack-owned per-thread receive scope lets native unp_externalize set
 * CLOEXEC before publication without changing native thread/socket layouts. */
struct rd_sock_recv_scope {struct rd_sock_recv_scope *next;thread_t thread;bool cloexec;};
static struct rd_sock_recv_scope *rd_sock_receivers[RD_SOCK_BUCKETS];
static unsigned rd_sock_thread_hash(thread_t thread){return ((uintptr_t)thread>>5)&(RD_SOCK_BUCKETS-1);}
static void rd_sock_recv_enter(struct rd_sock_recv_scope *scope,bool cloexec)
{
 scope->thread=current_thread();scope->cloexec=cloexec;unsigned bucket=rd_sock_thread_hash(scope->thread);
 lck_spin_lock(&rd_sock_lock);scope->next=rd_sock_receivers[bucket];rd_sock_receivers[bucket]=scope;lck_spin_unlock(&rd_sock_lock);
}
static void rd_sock_recv_leave(struct rd_sock_recv_scope *scope)
{
 unsigned bucket=rd_sock_thread_hash(scope->thread);lck_spin_lock(&rd_sock_lock);
 struct rd_sock_recv_scope **link=&rd_sock_receivers[bucket];while(*link&&*link!=scope)link=&(*link)->next;
 if(*link)*link=scope->next;lck_spin_unlock(&rd_sock_lock);
}
bool rd_linux_socket_recv_cloexec(void)
{
 thread_t thread=current_thread();bool cloexec=false;lck_spin_lock(&rd_sock_lock);
 for(struct rd_sock_recv_scope *s=rd_sock_receivers[rd_sock_thread_hash(thread)];s;s=s->next)if(s->thread==thread){cloexec=s->cloexec;break;}
 lck_spin_unlock(&rd_sock_lock);return cloexec;
}
