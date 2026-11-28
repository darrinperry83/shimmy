typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="SOCKET_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
struct addr {unsigned short family;char path[108];};
struct iov {void *base;U size;};
struct msg {void *name;unsigned namelen,pad;struct iov *iov;U count;void *control;U capacity;unsigned flags,pad2;};
struct control {U length;int level,type,pid;unsigned uid,gid,pad;};
struct event {unsigned events,pad;U data;};
static void trace_value(long n)
{char bytes[32];unsigned used=0;U v=n<0?0-(U)n:(U)n;do{bytes[used++]=(char)('0'+v%10);v/=10;}while(v);if(n<0)bytes[used++]='-';for(unsigned i=0;i<used/2;i++){char t=bytes[i];bytes[i]=bytes[used-i-1];bytes[used-i-1]=t;}bytes[used++]='\n';S(64,2,bytes,used,0,0,0);}
static int pair_probe(void)
{
 long slot=S(56,-100,"/probe",0,0,0,0);CHECK(slot>=0&&S(57,slot,0,0,0,0,0)==0);
 CHECK(S(199,1,0x80802,0,(void *)1,0,0)==-14);
 long reused=S(56,-100,"/probe",0,0,0,0);CHECK(reused==slot&&S(57,reused,0,0,0,0,0)==0);
 int pair[2]={-1,-1};CHECK(S(199,1,0x80802,0,pair,0,0)==0&&pair[0]>=0&&pair[1]>=0&&pair[0]!=pair[1]);
 for(unsigned i=0;i<2;i++)CHECK(S(25,pair[i],1,0,0,0,0)==1&&(S(25,pair[i],3,0,0,0,0)&0x800));
 int on=1;CHECK(S(208,pair[0],1,16,&on,4,0)==0);
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){CHECK(S(57,pair[0],0,0,0,0,0)==0);CHECK(S(206,pair[1],0,0,0,0,0)==0);CHECK(S(64,pair[1],"PAIR",4,0,0,0)==4);CHECK(S(57,pair[1],0,0,0,0,0)==0);S(94,37,0,0,0,0,0);return 202;}
 CHECK(S(57,pair[1],0,0,0,0,0)==0);int status=0;CHECK(S(260,child,&status,0,0,0,0)==child&&status==(37<<8));
 char data[16]={0};struct iov iov={data,sizeof(data)};struct control control={0};struct msg message={0,0,0,&iov,1,&control,sizeof(control),0,0};
 unsigned uid=(unsigned)S(174,0,0,0,0,0,0),gid=(unsigned)S(176,0,0,0,0,0,0);
 CHECK(S(212,pair[0],&message,0,0,0,0)==0&&control.pid==child&&control.uid==uid&&control.gid==gid&&control.length==28);
 message.capacity=sizeof(control);CHECK(S(212,pair[0],&message,0,0,0,0)==4&&data[0]=='P'&&data[3]=='R'&&control.pid==child);
 message.capacity=sizeof(control);long empty=S(212,pair[0],&message,0x40,0,0,0);if(empty!=-11)trace_value(empty);CHECK(empty==-11);CHECK(S(57,pair[0],0,0,0,0,0)==0);
 static const char pass[]="LINUX_UNIX_DATAGRAM_PAIR_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
struct socket_time { long sec, subsecond; };
static int timeout_probe(void)
{
    int pair[2];
    CHECK(S(199,1,0x80002,0,pair,0,0)==0);
    struct socket_time timeout = {0, 40000}, readback, before, after;
    unsigned length = sizeof(readback);
    CHECK(S(208,pair[0],1,20,&timeout,sizeof(timeout),0)==0);
    CHECK(S(209,pair[0],1,66,&readback,&length,0)==0 && length==sizeof(readback));
    CHECK(readback.sec==0 && readback.subsecond>=40000 && readback.subsecond<=50000);
    CHECK(S(208,pair[0],1,67,&timeout,sizeof(timeout),0)==0);
    length=sizeof(readback);
    CHECK(S(209,pair[0],1,21,&readback,&length,0)==0 && length==sizeof(readback));
    CHECK(readback.sec==0 && readback.subsecond>=40000 && readback.subsecond<=50000);
    CHECK(S(113,1,&before,0,0,0,0)==0);
    char byte;
    CHECK(S(63,pair[0],&byte,1,0,0,0)==-11);
    CHECK(S(113,1,&after,0,0,0,0)==0);
    long elapsed=(after.sec-before.sec)*1000000000L+after.subsecond-before.subsecond;
    CHECK(elapsed>=30000000L && elapsed<3000000000L);
    timeout.subsecond=1000000;
    CHECK(S(208,pair[0],1,66,&timeout,sizeof(timeout),0)==-33);
    CHECK(S(208,pair[0],1,20,&timeout,8,0)==-22);
    CHECK(S(57,pair[0],0,0,0,0,0)==0 && S(57,pair[1],0,0,0,0,0)==0);
    return 0;
}

struct address4 { unsigned short family, port; unsigned char ip[4], pad[8]; };
struct address6 { unsigned short family, port; unsigned flow; unsigned char ip[16]; unsigned scope; };
static int udp_error_probe(int family, int connected)
{
    union {
        struct address4 v4;
        struct address6 v6;
    } destination={0}, source={0};
    int level=family==2?0:41, option=family==2?11:25;
    unsigned length=family==2?sizeof(destination.v4):sizeof(destination.v6);
    if (family==2) {
        destination.v4.family=2;
        destination.v4.ip[0]=127;
        destination.v4.ip[3]=1;
    } else {
        destination.v6.family=10;
        destination.v6.ip[15]=1;
    }
    long target=S(198,family,0x80002,17,0,0,0);
    long client=S(198,family,0x80802,17,0,0,0);
    CHECK(target>=0 && client>=0);
    CHECK(S(200,target,&destination,length,0,0,0)==0);
    CHECK(S(204,target,&destination,&length,0,0,0)==0);
    unsigned short port=family==2?destination.v4.port:destination.v6.port;
    CHECK(port && S(57,target,0,0,0,0,0)==0);
    if (connected) CHECK(S(203,client,&destination,length,0,0,0)==0);
    int enabled=0, one=1;
    unsigned option_length=sizeof(enabled);
    CHECK(S(209,client,level,option,&enabled,&option_length,0)==0 && !enabled);
    CHECK(S(208,client,level,option,&one,sizeof(one),0)==0);
    CHECK(S(209,client,level,option,&enabled,&option_length,0)==0 && enabled==1);
    long ep=S(20,0x80000,0,0,0,0,0);
    struct event status={.data=0x2041};
    CHECK(ep>=0 && S(21,ep,1,client,&status,0,0)==0);
    CHECK(S(206,client,"ICMP",4,0,connected?0:&destination,connected?0:length)==4);
    long count=S(22,ep,&status,1,2000,0,0);
    if (count!=1) {trace_value(family);trace_value(connected);trace_value(count);}
    CHECK(count==1 && status.events==8 && status.data==0x2041);
    int socket_error=0;
    CHECK(S(209,client,1,4,&socket_error,&option_length,0)==0 && socket_error==111);
    CHECK(S(22,ep,&status,1,0,0,0)==1 && status.events==8);

    char payload[8]={0};
    struct iov iov={payload,sizeof(payload)};
    struct {
        U length;
        int level,type;
        unsigned error;
        unsigned char origin,icmp_type,icmp_code,pad;
        unsigned detail,data;
        unsigned short offender_family,offender_port;
        unsigned char offender[24];
    } control={0};
    struct msg message={.name=&source,.namelen=sizeof(source),.iov=&iov,.count=1,
        .control=&control,.capacity=sizeof(control)};
    long received=S(212,client,&message,0x2000,0,0,0);
    if (received<0) trace_value(received);
    CHECK(received>=0 && received<=4 && (message.flags&0x2000));
    CHECK(!received || payload[0]=='I');
    CHECK(control.length==32+length && control.level==level && control.type==option);
    CHECK(control.error==111 && control.origin==(family==2?2:3));
    CHECK(control.icmp_type==(family==2?3:1) && control.icmp_code==(family==2?3:4));
    CHECK(control.offender_family==family && control.offender_port==0);
    CHECK(message.namelen==length);
    if (family==2) CHECK(source.v4.family==2 && source.v4.port==port && source.v4.ip[3]==1);
    else CHECK(source.v6.family==10 && source.v6.port==port && source.v6.ip[15]==1);
    CHECK(S(212,client,&message,0x2000,0,0,0)==-11);
    CHECK(S(22,ep,&status,1,0,0,0)==0);
    CHECK(S(57,ep,0,0,0,0,0)==0 && S(57,client,0,0,0,0,0)==0);
    return 0;
}

static int inet_probe(void)
{
    struct address4 address={.family=2,.ip={127,0,0,1}};
    long listener=S(198,2,0x80001,6,0,0,0);
    CHECK(listener>=0&&S(200,listener,&address,sizeof(address),0,0,0)==0);
    CHECK(S(201,listener,4,0,0,0,0)==0);
    unsigned length=sizeof(address);
    CHECK(S(204,listener,&address,&length,0,0,0)==0&&length==sizeof(address)&&address.family==2&&address.port);
    int socket_domain=0;
    length=sizeof(socket_domain);
    CHECK(S(209,listener,1,39,&socket_domain,&length,0)==0&&socket_domain==2);
    long client=S(198,2,0x80801,0,0,0,0);
    CHECK(client>=0);
    long connect_status=S(203,client,&address,sizeof(address),0,0,0);
    CHECK(connect_status==0||connect_status==-115);
    long connect_ep=S(20,0x80000,0,0,0,0,0);
    struct event connected={4,0,0x41};
    CHECK(connect_ep>=0&&S(21,connect_ep,1,client,&connected,0,0)==0);
    CHECK(S(22,connect_ep,&connected,1,2000,0,0)==1&&(connected.events&4)&&connected.data==0x41);
    struct {int fd; short events,revents;} pollfd={(int)client,0x106,0};
    struct socket_time poll_timeout={2,0};
    CHECK(S(73,&pollfd,1,&poll_timeout,0,0,0)==1&&pollfd.revents==0x104);
    int socket_error=-1;
    length=sizeof(socket_error);
    CHECK(S(209,client,1,4,&socket_error,&length,0)==0&&length==sizeof(socket_error)&&socket_error==0);
    CHECK(S(57,connect_ep,0,0,0,0,0)==0);
    struct address4 peer={0}; length=sizeof(peer);
    long server=S(242,listener,&peer,&length,0x80800,0,0);
    CHECK(server>=0&&length==sizeof(peer)&&peer.family==2&&peer.port&&peer.ip[0]==127&&peer.ip[3]==1);
    CHECK(S(25,server,1,0,0,0,0)==1&&(S(25,server,3,0,0,0,0)&0x800));
    char byte=0;
    CHECK(S(206,client,"t",1,0,0,0)==1);
    long ep=S(20,0x80000,0,0,0,0,0);
    struct event event={1,0,0x42};
    CHECK(ep>=0&&S(21,ep,1,server,&event,0,0)==0);
    CHECK(S(22,ep,&event,1,2000,0,0)==1&&(event.events&1)&&event.data==0x42);
    long received=S(207,server,&byte,1,0,0,0);
    if(received!=1)trace_value(received);
    CHECK(received==1&&byte=='t'&&S(57,ep,0,0,0,0,0)==0);
    CHECK(S(57,server,0,0,0,0,0)==0&&S(57,client,0,0,0,0,0)==0&&S(57,listener,0,0,0,0,0)==0);
    struct address6 address_v6={.family=10,.ip={[15]=1}};
    long rx=S(198,10,0x80002,17,0,0,0), tx=S(198,10,0x80002,0,0,0,0);
    CHECK(rx>=0&&tx>=0&&S(200,rx,&address_v6,sizeof(address_v6),0,0,0)==0);
    length=sizeof(address_v6);
    CHECK(S(204,rx,&address_v6,&length,0,0,0)==0&&length==sizeof(address_v6)&&address_v6.family==10&&address_v6.port);
    CHECK(S(206,tx,"u",1,0,&address_v6,sizeof(address_v6))==1);
    struct address6 from={0}; length=sizeof(from);
    CHECK(S(207,rx,&byte,1,0,&from,&length)==1&&byte=='u'&&length==sizeof(from)&&from.family==10&&from.ip[15]==1);
    CHECK(S(57,rx,0,0,0,0,0)==0&&S(57,tx,0,0,0,0,0)==0);
    return 0;
}

struct netlink_address { unsigned short family,pad; unsigned port,groups; };
struct netlink_header { unsigned length; unsigned short type,flags; unsigned sequence,port; };
struct route_link { unsigned char family,pad; unsigned short type; unsigned index,flags,change; };
struct route_addr { unsigned char family,prefix,flags,scope; unsigned index; };

static int route_probe(void)
{
    long fd=S(198,16,0x80803,0,0,0,0);
    CHECK(fd>=0);
    struct netlink_address local={.family=16}, kernel={.family=16};
    CHECK(S(200,fd,&local,sizeof(local),0,0,0)==0);
    unsigned length=sizeof(local);
    CHECK(S(204,fd,&local,&length,0,0,0)==0&&length==sizeof(local)&&local.family==16&&local.port&&local.groups==0);
    int protocol=-1;
    length=sizeof(protocol);
    CHECK(S(209,fd,1,38,&protocol,&length,0)==0&&protocol==0);
    long ep=S(20,0x80000,0,0,0,0,0);
    struct event event={.events=1,.data=42};
    CHECK(ep>=0&&S(21,ep,1,fd,&event,0,0)==0);

    unsigned loopback=0;
    for (unsigned sequence=1;sequence<=2;sequence++) {
        struct netlink_header request={.type=sequence==1?18:22,.flags=0x301,.sequence=sequence};
        struct route_link link={0};
        struct route_addr address={.family=2};
        unsigned char unused_attributes[128]={0};
        struct iov iov[3]={{&request,sizeof(request)},
            {sequence==1?(void *)&link:(void *)&address,sequence==1?sizeof(link):sizeof(address)},
            {unused_attributes,sequence==1?0:sizeof(unused_attributes)}};
        request.length=sizeof(request)+iov[1].size;
        struct msg message={.name=&kernel,.namelen=sizeof(kernel),.iov=iov,.count=3};
        long expected=request.length+iov[2].size;
        long sent=S(211,fd,&message,0,0,0,0);
        if(sent!=expected)trace_value(sent);
        CHECK(sent==expected);
        int done=0, found=0;
        for (unsigned packet=0;packet<16&&!done;packet++) {
            CHECK(S(22,ep,&event,1,2000,0,0)==1&&(event.events&1)&&event.data==42);
            _Alignas(8) unsigned char data[8192];
            struct netlink_address source={0};
            length=sizeof(source);
            struct iov empty={data,0};
            struct msg peek={.iov=&empty,.count=1};
            long pending=S(212,fd,&peek,0x22,0,0,0);
            CHECK(pending>0&&pending<=(long)sizeof(data)&&(peek.flags&0x20));
            long size=S(207,fd,data,sizeof(data),0,&source,&length);
            CHECK(size==pending&&length==sizeof(source)&&source.family==16&&source.port==0&&source.groups==0);
            for (unsigned offset=0;offset<(unsigned)size;) {
                CHECK((unsigned)size-offset>=sizeof(struct netlink_header));
                const struct netlink_header *header=(const void *)(data+offset);
                CHECK(header->length>=sizeof(*header)&&header->length<=(unsigned)size-offset);
                CHECK(header->sequence==sequence&&header->port==local.port&&(header->flags&2));
                const unsigned char *body=data+offset+sizeof(*header);
                unsigned remaining=header->length-sizeof(*header);
                if (header->type==3) {
                    CHECK(remaining>=sizeof(int)&&*(const int *)body==0);
                    done=1;
                } else if (sequence==1&&header->type==16) {
                    CHECK(remaining>=sizeof(struct route_link));
                    const struct route_link *info=(const void *)body;
                    if (info->type==772&&(info->flags&8)) {
                        loopback=info->index;
                        found=loopback!=0;
                    }
                } else if (sequence==2&&header->type==20) {
                    CHECK(remaining>=sizeof(struct route_addr));
                    const struct route_addr *info=(const void *)body;
                    if (info->index==loopback&&info->family==2&&info->prefix==8) {
                        unsigned attribute=sizeof(*info);
                        while (remaining-attribute>=4) {
                            const unsigned short *fields=(const void *)(body+attribute);
                            CHECK(fields[0]>=4&&fields[0]<=remaining-attribute);
                            const unsigned char *ip=body+attribute+4;
                            if (fields[1]==2&&fields[0]==8&&ip[0]==127&&ip[1]==0&&ip[2]==0&&ip[3]==1) found=1;
                            attribute+=(fields[0]+3U)&~3U;
                            CHECK(attribute<=remaining);
                        }
                    }
                }
                offset+=(header->length+3U)&~3U;
                CHECK(offset<=(unsigned)size);
            }
        }
        CHECK(done&&found);
    }
    CHECK(S(57,ep,0,0,0,0,0)==0&&S(57,fd,0,0,0,0,0)==0);
    return 0;
}

static int seqpacket_probe(void)
{
    struct addr address={1,"/sequence"};
    long listener=S(198,1,0x80005,0,0,0,0);
    CHECK(listener>=0 && S(200,listener,&address,12,0,0,0)==0);
    CHECK(S(201,listener,4,0,0,0,0)==0);
    long client=S(198,1,0x80805,0,0,0,0);
    CHECK(client>=0 && S(203,client,&address,12,0,0,0)==0);
    long receiver=S(242,listener,0,0,0x80800,0,0);
    CHECK(receiver>=0);
    int type=0;
    unsigned length=sizeof(type);
    CHECK(S(209,receiver,1,3,&type,&length,0)==0 && type==5);

    CHECK(S(206,client,"first",5,0,0,0)==5);
    CHECK(S(206,client,"second",6,0,0,0)==6);
    char buffer[16]={0};
    struct iov part={buffer,2};
    struct msg message={.iov=&part,.count=1};
    CHECK(S(212,receiver,&message,0x22,0,0,0)==5 && (message.flags&0x20));
    CHECK(buffer[0]=='f' && buffer[1]=='i');
    CHECK(S(212,receiver,&message,0,0,0,0)==2 && (message.flags&0x20));
    part.size=sizeof(buffer);
    CHECK(S(212,receiver,&message,0,0,0,0)==6 && !(message.flags&0x20));
    CHECK(buffer[0]=='s' && buffer[5]=='d');
    CHECK(S(206,client,"",0,0,0,0)==0);
    CHECK(S(206,client,"R",1,0,0,0)==1);
    CHECK(S(207,receiver,buffer,sizeof(buffer),0,0,0)==0);
    CHECK(S(207,receiver,buffer,sizeof(buffer),0,0,0)==1 && buffer[0]=='R');

    int passcred=1;
    CHECK(S(208,receiver,1,16,&passcred,sizeof(passcred),0)==0);
    struct control control={0};
    message.control=&control;
    message.capacity=sizeof(control);
    CHECK(S(206,client,"c",1,0,0,0)==1);
    CHECK(S(212,receiver,&message,0,0,0,0)==1 && buffer[0]=='c');
    CHECK(control.level==1 && control.type==2 && control.pid==S(172,0,0,0,0,0,0));
    passcred=0;
    CHECK(S(208,receiver,1,16,&passcred,sizeof(passcred),0)==0);
    long passed=S(56,-100,"/probe",0,0,0,0);
    CHECK(passed>=0);
    struct {U length;int level,type,fd,pad;} rights={20,1,1,(int)passed,0};
    struct iov outgoing={"F",1};
    struct msg send_message={.iov=&outgoing,.count=1,.control=&rights,.capacity=sizeof(rights)};
    CHECK(S(211,client,&send_message,0,0,0,0)==1);
    rights.fd=-1;
    message.control=&rights;
    message.capacity=sizeof(rights);
    CHECK(S(212,receiver,&message,0x40000000,0,0,0)==1 && buffer[0]=='F' && rights.fd>=0);
    CHECK(rights.length==20 && rights.level==1 && rights.type==1 && S(25,rights.fd,1,0,0,0,0)==1);
    CHECK(S(57,rights.fd,0,0,0,0,0)==0 && S(57,passed,0,0,0,0,0)==0);
    CHECK(S(57,receiver,0,0,0,0,0)==0 && S(57,client,0,0,0,0,0)==0);
    CHECK(S(57,listener,0,0,0,0,0)==0 && S(35,-100,address.path,0,0,0,0)==0);

    int pair[2];
    CHECK(S(199,1,0x80805,0,pair,0,0)==0);
    int capacity=32768;
    CHECK(S(208,pair[0],1,7,&capacity,sizeof(capacity),0)==0);
    static char payload[16384];
    unsigned queued=0;
    long sent;
    for (;queued<32;queued++) {
        sent=S(206,pair[0],payload,sizeof(payload),0,0,0);
        if (sent<0) break;
        CHECK(sent==sizeof(payload));
    }
    CHECK(queued>0 && queued<32 && sent==-11);
    for (unsigned i=0;i<queued;i++) {
        CHECK(S(207,pair[1],payload,sizeof(payload),0,0,0)==sizeof(payload));
    }
    CHECK(S(206,pair[0],payload,sizeof(payload),0,0,0)==sizeof(payload));
    CHECK(S(207,pair[1],payload,sizeof(payload),0,0,0)==sizeof(payload));
    CHECK(S(57,pair[0],0,0,0,0,0)==0);
    CHECK(S(207,pair[1],payload,sizeof(payload),0,0,0)==0);
    CHECK(S(57,pair[1],0,0,0,0,0)==0);
    return 0;
}

static int main_probe(void)
{
 CHECK(pair_probe()==0);
 CHECK(timeout_probe()==0);
 CHECK(inet_probe()==0);
 CHECK(udp_error_probe(2,1)==0);
 CHECK(udp_error_probe(2,0)==0);
 CHECK(udp_error_probe(10,1)==0);
 CHECK(udp_error_probe(10,0)==0);
 CHECK(route_probe()==0);
 CHECK(seqpacket_probe()==0);
 unsigned own_uid=(unsigned)S(174,0,0,0,0,0,0),own_gid=(unsigned)S(176,0,0,0,0,0,0);
 struct addr address={1,"/notify"};int on=1;long fd=S(198,1,0x80802,0,0,0,0);CHECK(fd>=0);
 CHECK(S(25,fd,1,0,0,0,0)==1);CHECK((S(25,fd,3,0,0,0,0)&0x800)!=0);
 CHECK(S(200,fd,&address,10,0,0,0)==0);
 struct addr name={0};unsigned size=sizeof(name);CHECK(S(204,fd,&name,&size,0,0,0)==0&&size==10&&name.family==1&&name.path[0]=='/'&&name.path[6]=='y');
 CHECK(S(208,fd,1,16,&on,4,0)==0);int enabled=0;size=4;CHECK(S(209,fd,1,16,&enabled,&size,0)==0&&enabled==1&&size==4);
#ifdef RD_SOCKET_CONSTRAINTS
 CHECK(S(208,fd,1,76,&on,4,0)==-92);
#endif
 size=4;int type=0;CHECK(S(209,fd,1,3,&type,&size,0)==0&&type==2);
 CHECK(S(24,fd,20,0,0,0,0)==20);CHECK(S(57,fd,0,0,0,0,0)==0);fd=20;
 long ep=S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);struct event interest={1,0,0x12345678};CHECK(S(21,ep,1,fd,&interest,0,0)==0);
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){
  CHECK(S(57,fd,0,0,0,0,0)==0);long send=S(198,1,0x80002,0,0,0,0);CHECK(send>=0);
  CHECK(S(206,send,"ONE!",4,0,&address,10)==4);
  CHECK(S(203,send,&address,10,0,0,0)==0);
  struct iov pieces[2]={{"TW",2},{"O!",2}};struct msg message={0,0,0,pieces,2,0,0,0,0};CHECK(S(211,send,&message,0,0,0,0)==4);
  CHECK(S(206,send,"THREE",5,0,0,0)==5);
  CHECK(S(57,send,0,0,0,0,0)==0);return 37;
 }
 int status=0;CHECK(S(260,child,&status,0,0,0,0)==child&&status==(37<<8));
 struct event event={0};CHECK(S(22,ep,&event,1,1000,0,0)==1&&(event.events&1)&&event.data==0x12345678);
 char data[16]={0};struct iov parts[2]={{data,1},{data+1,15}};struct control control={0};struct msg message={0,0,0,parts,2,&control,sizeof(control),0,0};
 CHECK(S(212,fd,&message,2,0,0,0)==4&&data[0]=='O'&&data[3]=='!'&&control.length==28&&control.level==1&&control.type==2&&control.pid==child&&control.uid==own_uid&&control.gid==own_gid&&message.capacity==32&&message.flags==0);
 on=0;CHECK(S(208,fd,1,16,&on,4,0)==0);control.length=0xfeed;
 message.capacity=sizeof(control);CHECK(S(212,fd,&message,0,0,0,0)==4&&message.capacity==0&&control.length==0xfeed);
 on=1;CHECK(S(208,fd,1,16,&on,4,0)==0);
 message.capacity=sizeof(control);CHECK(S(212,fd,&message,0,0,0,0)==4&&data[0]=='T'&&data[2]=='O'&&control.pid==child);
 parts[0].size=1;parts[1].size=1;message.capacity=8;control.length=0xfeed;
 CHECK(S(212,fd,&message,0,0,0,0)==2&&(message.flags&0x28)==0x28&&message.capacity==0&&control.length==0xfeed);
 message.capacity=sizeof(control);CHECK(S(212,fd,&message,0x40,0,0,0)==-11);
 CHECK(S(21,ep,2,fd,0,0,0)==0&&S(57,ep,0,0,0,0,0)==0);
 CHECK(S(57,fd,0,0,0,0,0)==0&&S(35,-100,"/notify",0,0,0,0)==0);
#ifdef RD_SOCKET_CONSTRAINTS
 CHECK(S(198,127,2,0,0,0,0)==-97&&S(198,1,6,0,0,0,0)==-93);
 long limited=S(198,1,2,0,0,0,0);CHECK(limited>=0);struct addr abstract={1,""};
 CHECK(S(200,limited,&abstract,8,0,0,0)==0);
 control.length=28;control.level=1;control.type=2;
 struct msg explicit_credentials={0,0,0,parts,1,&control,sizeof(control),0,0};CHECK(S(211,limited,&explicit_credentials,0,0,0,0)==-95);
 CHECK(S(57,limited,0,0,0,0,0)==0);static const char bound[]="XNU_SOCKET_BOUNDARIES_PASS\n";S(64,1,bound,sizeof(bound)-1,0,0,0);
#endif
 static const char pass[]="LINUX_UNIX_DATAGRAM_CORE_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
void _start(void){int status=main_probe();S(94,status,0,0,0,0,0);for(;;){}}
