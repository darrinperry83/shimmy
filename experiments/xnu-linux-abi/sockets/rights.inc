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

static struct rd_sock_netlink_source
rd_sock_netlink_source(struct mbuf *control)
{
 struct rd_sock_netlink_source source={};
 for(struct mbuf *m=control;m;m=m->m_next){
  if(m->m_len<(int)CMSG_LEN(sizeof(source)))continue;
  struct cmsghdr *c=mtod(m,struct cmsghdr *);
  if(c->cmsg_level==SOL_SOCKET&&c->cmsg_type==RD_SCM_NETLINK_SOURCE&&c->cmsg_len==CMSG_LEN(sizeof(source))){
   memcpy(&source,CMSG_DATA(c),sizeof(source));
   break;
  }
 }
 return source;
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
  if(c->cmsg_type==RD_SCM_NETLINK_SOURCE){
   if(!pktinfo)continue;
   struct rd_sock_netlink_source source;
   if(c->cmsg_len!=CMSG_LEN(sizeof(source)))return EIO;
   memcpy(&source,CMSG_DATA(c),sizeof(source));
   struct {uint64_t length;int32_t level,type;uint32_t group,pad;} output={
           .length=MIN(available,20U),.level=270,.type=3,.group=source.group};
   size_t bytes=available<16?0:MIN(available,sizeof(output));
   if(bytes&&copyout(&output,msg->control+used,bytes))return EFAULT;
   if(bytes<20)msg->flags|=8;
   used+=bytes;
  }else if(c->cmsg_type==RD_SCM_PACKET_AUX){
   struct rd_packet_aux aux;
   if(c->cmsg_len!=CMSG_LEN(sizeof(aux)))return EIO;
   memcpy(&aux,CMSG_DATA(c),sizeof(aux));
   struct {uint64_t length;int32_t level,type;struct rd_packet_aux aux;uint32_t pad;} output={
    .length=MIN(available,36U),.level=263,.type=8,.aux=aux};
   size_t bytes=available<16?0:MIN(available,sizeof(output));
   if(bytes&&copyout(&output,msg->control+used,bytes))return EFAULT;
   if(bytes<36)msg->flags|=8;
   used+=bytes;
  }else if(c->cmsg_type==SCM_CREDS){
   if(!passcred)continue;if(c->cmsg_len!=CMSG_LEN(12))return EIO;
   struct {uint64_t length;int32_t level,type;unsigned char payload[12],pad[4];} output={.length=MIN(available,28U),.level=1,.type=2};memcpy(output.payload,CMSG_DATA(c),12);
   size_t bytes=available<16?0:MIN(available,sizeof(output));
   if(bytes&&copyout(&output,msg->control+used,bytes))return EFAULT;
   if(bytes<28)msg->flags|=8;used+=bytes;
  }else if(c->cmsg_type==SCM_RIGHTS){
   unsigned count=(c->cmsg_len-CMSG_LEN(0))/sizeof(int);if(count>253)return EIO;
   if(peek){
    /* XNU exposes placeholders for peeked rights. With no room for a
     * descriptor, Linux returns the data and marks the control truncated. */
    if(count&&available>=20)return ENOTSUP;
    if(count)msg->flags|=8;
    continue;
   }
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

struct rd_inet_control_header { uint64_t length; int32_t level, type; };
_Static_assert(sizeof(struct rd_inet_control_header)==16,"Linux cmsghdr");

static int
rd_inet_send_control(struct socket *so, struct rd_sock_msg *msg, struct mbuf **output)
{
    *output=NULL;
    if (!msg->controllen) return 0;
    if (so->so_type!=SOCK_DGRAM) return ENOTSUP;
    struct rd_inet_control_header header;
    if (msg->controllen<sizeof(header)) return EINVAL;
    if (copyin(msg->control,&header,sizeof(header))) return EFAULT;
    if (header.length<sizeof(header)||header.length>msg->controllen) return EINVAL;
    if (msg->controllen>=roundup(header.length,8)+sizeof(header)) return ENOTSUP;

    union { struct in_pktinfo v4; struct in6_pktinfo v6; } packet;
    size_t size=header.length-sizeof(header);
    unsigned index;
    int native;
    if (header.level==IPPROTO_IP && header.type==RD_IP_PKTINFO && SOCK_DOM(so)==AF_INET) {
        if (size!=sizeof(packet.v4)) return EINVAL;
        if (copyin(msg->control+sizeof(header),&packet.v4,size)) return EFAULT;
        index=packet.v4.ipi_ifindex;
        native=IP_PKTINFO;
    } else if (header.level==IPPROTO_IPV6 && header.type==RD_IPV6_PKTINFO && SOCK_DOM(so)==AF_INET6) {
        if (size!=sizeof(packet.v6)) return EINVAL;
        if (copyin(msg->control+sizeof(header),&packet.v6,size)) return EFAULT;
        index=packet.v6.ipi6_ifindex;
        native=IPV6_PKTINFO;
    } else {
        return ENOTSUP;
    }

    socket_lock(so,1);
    struct inpcb *pcb=sotoinpcb(so);
    unsigned bound=pcb&&pcb->inp_boundifp?ifnet_index(pcb->inp_boundifp):0;
    socket_unlock(so,1);
    if (bound && index && index!=bound) return EINVAL;
    /* Darwin gives an explicit interface precedence over an IPv4 source
     * address. A socket already bound to that interface needs no override. */
    if (bound && index==bound && native==IP_PKTINFO) packet.v4.ipi_ifindex=0;

    *output=sbcreatecontrol((caddr_t)&packet,(int)size,native,header.level);
    return *output?0:ENOBUFS;
}

static int
rd_inet_output_controls(struct mbuf *control, struct rd_sock_msg *msg)
{
    size_t capacity=msg->control?msg->pad2:0, used=0;
    for (struct mbuf *m=control;m;m=m->m_next) {
        size_t remaining=(size_t)m->m_len;
        const uint8_t *position=mtod(m,const uint8_t *);
        while (remaining>=CMSG_LEN(0)) {
            const struct cmsghdr *native=(const struct cmsghdr *)(const void *)position;
            if (native->cmsg_len<CMSG_LEN(0)||native->cmsg_len>remaining) return EIO;
            size_t size=native->cmsg_len-CMSG_LEN(0);
            const void *payload=CMSG_DATA(__DECONST(struct cmsghdr *,native));
            int type=0, ttl=0;
            struct in_pktinfo packet;
            if (native->cmsg_level==IPPROTO_IP) {
                if (native->cmsg_type==IP_PKTINFO && size==sizeof(packet)) {
                    memcpy(&packet,payload,sizeof(packet));
                    if (!packet.ipi_spec_dst.s_addr && !IN_MULTICAST(ntohl(packet.ipi_addr.s_addr)) &&
                        packet.ipi_addr.s_addr!=INADDR_BROADCAST) {
                        packet.ipi_spec_dst=packet.ipi_addr;
                    }
                    payload=&packet;
                    type=RD_IP_PKTINFO;
                } else if (native->cmsg_type==IP_RECVTTL && size==1) {
                    ttl=*(const uint8_t *)payload;
                    payload=&ttl;
                    type=RD_IP_TTL;
                }
            } else if (native->cmsg_level==IPPROTO_IPV6) {
                if (native->cmsg_type==IPV6_PKTINFO && size==sizeof(struct in6_pktinfo)) type=RD_IPV6_PKTINFO;
                else if (native->cmsg_type==IPV6_HOPLIMIT && size==sizeof(int)) type=RD_IPV6_HOPLIMIT;
            }
            size_t step=CMSG_SPACE(size);
            if (type) {
                if (type==RD_IP_TTL && native->cmsg_level==IPPROTO_IP) size=sizeof(ttl);
                struct rd_inet_control_header linux_header={
                    .length=sizeof(linux_header)+size,.level=native->cmsg_level,.type=type,
                };
                size_t available=capacity-used;
                if (available<linux_header.length) msg->flags|=8;
                if (available<sizeof(linux_header)) goto done;
                size_t bytes=MIN(size,available-sizeof(linux_header));
                linux_header.length=sizeof(linux_header)+bytes;
                if (copyout(&linux_header,msg->control+used,sizeof(linux_header)) ||
                    (bytes && copyout(payload,msg->control+used+sizeof(linux_header),bytes))) return EFAULT;
                size_t padded=MIN(available,roundup(linux_header.length,8));
                uint64_t zero=0;
                if (padded>linux_header.length &&
                    copyout(&zero,msg->control+used+linux_header.length,padded-linux_header.length)) return EFAULT;
                used+=padded;
            }
            if (step>remaining) break;
            remaining-=step;
            position+=step;
        }
    }
done:
    msg->controllen=used;
    return 0;
}
