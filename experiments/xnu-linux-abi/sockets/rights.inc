/* Linux control layout at the ABI edge; XNU owns transfer and Unix GC. */
static void rd_sock_close_received(proc_t p,int *fd)
{if(*fd>=0){(void)close_nocancel(p,current_cached_proc_cred(p),*fd);*fd=-1;}}
static void rd_sock_discard_received(proc_t p,struct mbuf *control,bool peek)
{
 if(peek)return; /* Darwin peek control contains zeroed pointer placeholders. */
 for(struct mbuf *m=control;m;m=m->m_next){
  if(m->m_len<(int)sizeof(struct cmsghdr))continue;struct cmsghdr *c=mtod(m,struct cmsghdr *);
  if(c->cmsg_level!=SOL_SOCKET||c->cmsg_type!=SCM_RIGHTS||c->cmsg_len<CMSG_LEN(0)||c->cmsg_len>(uint32_t)m->m_len)continue;
  unsigned count=(c->cmsg_len-CMSG_LEN(0))/sizeof(int);int *fds=(int *)CMSG_DATA(c);
  for(unsigned i=0;i<count;i++)rd_sock_close_received(p,&fds[i]);
 }
}
static int rd_sock_send_control(struct rd_sock_msg *msg,struct mbuf **out)
{
 *out=NULL;if(!msg->controllen)return 0;if(msg->controllen<16)return EINVAL;
 struct {uint64_t length;int32_t level,type;} header;
 if(copyin(msg->control,&header,sizeof(header)))return EFAULT;
 if(header.length<16||header.length>msg->controllen)return EINVAL;
 if(header.level!=1||header.type!=1)return ENOTSUP;
 uint64_t bytes=header.length-16;
 if(bytes%sizeof(int)||bytes/sizeof(int)>253)return EINVAL;
 /* A second control header needs its own validated native representation. */
 if(msg->controllen>=((header.length+7)&~7ULL)&&msg->controllen-((header.length+7)&~7ULL)>=16)return ENOTSUP;
 if(!bytes)return 0;
 struct mbuf *m=m_get(M_WAIT,MT_CONTROL);if(!m)return ENOBUFS;
 MCLGET(m,M_WAIT);if(!(m->m_flags&M_EXT)){m_free(m);return ENOBUFS;}
 /* unp_internalize expands each fd into a fileglob pointer in this cluster. */
 struct cmsghdr *native=mtod(m,struct cmsghdr *);native->cmsg_len=CMSG_LEN((uint32_t)bytes);native->cmsg_level=SOL_SOCKET;native->cmsg_type=SCM_RIGHTS;m->m_len=(int)native->cmsg_len;
 if(copyin(msg->control+16,CMSG_DATA(native),(size_t)bytes)){m_free(m);return EFAULT;}
 *out=m;return 0;
}
static int
rd_sock_output_timestamp(struct mbuf **control,struct rd_sock_msg *msg,unsigned mode,uint32_t capacity,uint64_t *used)
{
 struct timespec time;
 struct mbuf *head=*control;
 if(head&&head->m_len>=(int)sizeof(struct cmsghdr)){
  struct cmsghdr *c=mtod(head,struct cmsghdr *);
  if(c->cmsg_level==SOL_SOCKET&&c->cmsg_type==RD_SCM_PACKET_TIME){
   if(c->cmsg_len!=CMSG_LEN(sizeof(time))||c->cmsg_len>(uint32_t)head->m_len)return EIO;
   memcpy(&time,CMSG_DATA(c),sizeof(time));
   *control=head->m_next;
  }
 }
 if(!mode)return 0;
 /* Linux also returns a timestamp when enabled after the packet was queued. */
 if(head==*control)nanotime(&time);
 struct {uint64_t length;int32_t level,type;int64_t seconds,fraction;} output={
  .length=MIN(capacity,32U),.level=1,.type=(int32_t)mode,.seconds=time.tv_sec,
  .fraction=mode==RD_SO_TIMESTAMP?time.tv_nsec/1000:time.tv_nsec,
 };
 size_t bytes=capacity<16?0:(size_t)output.length;
 if(bytes&&copyout(&output,msg->control,bytes))return EFAULT;
 if(bytes<sizeof(output))msg->flags|=8;
 *used=bytes;
 return 0;
}

static uint32_t
rd_sock_route_group(struct mbuf *control)
{
 for(struct mbuf *m=control;m;m=m->m_next){
  if(m->m_len<(int)CMSG_LEN(sizeof(uint32_t)))continue;
  struct cmsghdr *c=mtod(m,struct cmsghdr *);
  if(c->cmsg_level==SOL_SOCKET&&c->cmsg_type==RD_SCM_ROUTE_GROUP&&c->cmsg_len==CMSG_LEN(sizeof(uint32_t))){
   uint32_t group;
   memcpy(&group,CMSG_DATA(c),sizeof(group));
   return group;
  }
 }
 return 0;
}

static int rd_sock_output_controls(proc_t p,struct mbuf *control,struct rd_sock_msg *msg,bool passcred,unsigned timestamp,bool pktinfo,bool peek)
{
 uint32_t capacity=msg->control?msg->pad2:0;uint64_t used=0;msg->controllen=0;
 int error=rd_sock_output_timestamp(&control,msg,timestamp,capacity,&used);
 if(error)return error;
 for(struct mbuf *m=control;m;m=m->m_next){
  if(m->m_len<(int)sizeof(struct cmsghdr))return EIO;
  struct cmsghdr *c=mtod(m,struct cmsghdr *);
  if(c->cmsg_len<CMSG_LEN(0)||c->cmsg_len>(uint32_t)m->m_len)return EIO;
  if(c->cmsg_level!=SOL_SOCKET)return ENOTSUP;
  uint32_t available=capacity>(uint32_t)used?capacity-(uint32_t)used:0;
  if(c->cmsg_type==RD_SCM_ROUTE_GROUP){
   if(!pktinfo)continue;
   if(c->cmsg_len!=CMSG_LEN(sizeof(uint32_t)))return EIO;
   struct {uint64_t length;int32_t level,type;uint32_t group,pad;} output={
           .length=MIN(available,20U),.level=270,.type=3};
   memcpy(&output.group,CMSG_DATA(c),sizeof(output.group));
   size_t bytes=available<16?0:MIN(available,sizeof(output));
   if(bytes&&copyout(&output,msg->control+used,bytes))return EFAULT;
   if(bytes<20)msg->flags|=8;
   used+=bytes;
  }else if(c->cmsg_type==SCM_CREDS){
   if(!passcred)continue;if(c->cmsg_len!=CMSG_LEN(12))return EIO;
   struct {uint64_t length;int32_t level,type;unsigned char payload[12],pad[4];} output={.length=MIN(available,28U),.level=1,.type=2};memcpy(output.payload,CMSG_DATA(c),12);
   size_t bytes=available<16?0:MIN(available,sizeof(output));
   if(bytes&&copyout(&output,msg->control+used,bytes))return EFAULT;
   if(bytes<28)msg->flags|=8;used+=bytes;
  }else if(c->cmsg_type==SCM_RIGHTS){
   if(peek)return ENOTSUP;
   unsigned count=(c->cmsg_len-CMSG_LEN(0))/sizeof(int);if(count>253)return EIO;
   int *fds=(int *)CMSG_DATA(c);unsigned keep=available<20?0:MIN(count,(available-16)/4);
   struct {uint64_t length;int32_t level,type;int fds[253];uint32_t pad;} output={.length=16+keep*4,.level=1,.type=1};
   for(unsigned i=0;i<keep;i++)output.fds[i]=fds[i];
   size_t bytes=keep?MIN((size_t)available,((size_t)output.length+7)&~7UL):0;
   if(bytes&&copyout(&output,msg->control+used,bytes)){keep=0;bytes=0;}
   for(unsigned i=keep;i<count;i++)rd_sock_close_received(p,&fds[i]);
   if(keep<count)msg->flags|=8;used+=bytes;
  }else return ENOTSUP;
 }
 msg->controllen=used;return 0;
}
