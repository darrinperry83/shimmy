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
    long client=S(198,2,0x80001,0,0,0,0);
    CHECK(client>=0&&S(203,client,&address,sizeof(address),0,0,0)==0);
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

static int main_probe(void)
{
 CHECK(pair_probe()==0);
 CHECK(timeout_probe()==0);
 CHECK(inet_probe()==0);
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
 CHECK(S(198,127,2,0,0,0,0)==-97&&S(198,1,5,0,0,0,0)==-93);
 long limited=S(198,1,2,0,0,0,0);CHECK(limited>=0);struct addr abstract={1,""};
 CHECK(S(200,limited,&abstract,8,0,0,0)==0);
 control.length=28;control.level=1;control.type=2;
 struct msg explicit_credentials={0,0,0,parts,1,&control,sizeof(control),0,0};CHECK(S(211,limited,&explicit_credentials,0,0,0,0)==-95);
 CHECK(S(57,limited,0,0,0,0,0)==0);static const char bound[]="XNU_SOCKET_BOUNDARIES_PASS\n";S(64,1,bound,sizeof(bound)-1,0,0,0);
#endif
 static const char pass[]="LINUX_UNIX_DATAGRAM_CORE_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
void _start(void){int status=main_probe();S(94,status,0,0,0,0,0);for(;;){}}
