/* Shared Linux/XNU service-IPC contract. Native implementation must pass the
 * identical ELF; a Linux reference alone never promotes the runtime gate. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char text[]="STREAM_CHECK " #e "\n";S(64,2,text,sizeof(text)-1,0,0,0);long failure=S(56,-100,"/failure",0x41,0600,0,0);if(failure>=0){S(64,failure,text,sizeof(text)-1,0,0,0);S(82,failure,0,0,0,0,0);S(57,failure,0,0,0,0,0);}return 203;}}while(0)
struct addr {unsigned short family;char path[108];};
struct cred {int pid;unsigned uid,gid;};
struct iov {void *base;U size;};
struct msg {void *name;unsigned namelen,pad;struct iov *iov;U count;void *control;U capacity;unsigned flags,pad2;};
struct mmsg {struct msg message;unsigned length,pad;};
struct rights {U length;int level,type,fd,pad;};
struct event {unsigned events,pad;U data;};
static int option(int fd,int name,int expected)
{int value=-1;unsigned length=sizeof(value);return S(209,fd,1,name,&value,&length,0)==0&&length==4&&value==expected;}
static int identity(int fd,int pid,unsigned uid,unsigned gid)
{struct cred c={0};unsigned length=sizeof(c);return S(209,fd,1,17,&c,&length,0)==0&&length==sizeof(c)&&c.pid==pid&&c.uid==uid&&c.gid==gid;}
static int closefd(int fd){return S(57,fd,0,0,0,0,0)==0;}
static int peer_groups(void)
{
 unsigned groups[16]={0}, len=sizeof(groups);
 long idle=S(198,1,1,0,0,0,0);CHECK(idle>=0);
 CHECK(S(209,idle,1,59,groups,&len,0)==-61&&closefd((int)idle));
 if(S(175,0,0,0,0,0,0)!=0){
  unsigned own[16]={0};long count=S(158,16,own,0,0,0,0);
  CHECK(count>=0);
  int pair[2];CHECK(S(199,1,0x80002,0,pair,0,0)==0);
  len=sizeof(groups);CHECK(S(209,pair[0],1,59,groups,&len,0)==0&&len==4*(unsigned)count);
  for(long index=0;index<count;index++)CHECK(groups[index]==own[index]);
  CHECK(closefd(pair[0])&&closefd(pair[1]));
  return 0;
 }
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){
  const unsigned initial[]={30013,30012,30012}, changed[]={30021};
  CHECK(S(159,3,initial,0,0,0,0)==0);
  int pair[2];CHECK(S(199,1,0x80001,0,pair,0,0)==0);
  CHECK(S(159,1,changed,0,0,0,0)==0);
  len=4;groups[0]=99;
  CHECK(S(209,pair[0],1,59,groups,&len,0)==-34&&len==12&&groups[0]==99);
  len=sizeof(groups);
  CHECK(S(209,pair[0],1,59,groups,&len,0)==0&&len==12&&groups[0]==30012&&groups[1]==30012&&groups[2]==30013);
  CHECK(S(209,pair[1],1,59,1,&len,0)==-14);
  CHECK(closefd(pair[0])&&closefd(pair[1]));
  S(94,0,0,0,0,0,0);return 203;
 }
 int status=-1;CHECK(S(260,child,&status,0,0,0,0)==child&&status==0);
 return 0;
}
static int transfer(void)
{
 int pair[2]={-1,-1};CHECK(S(199,1,0x80801,0,pair,0,0)==0);
 U status[16]={0};CHECK(S(80,pair[0],status,0,0,0,0)==0&&(((unsigned *)status)[4]&0170000)==0140000);
 int pid=(int)S(172,0,0,0,0,0,0);unsigned uid=(unsigned)S(174,0,0,0,0,0,0),gid=(unsigned)S(176,0,0,0,0,0,0);
 CHECK(identity(pair[0],pid,uid,gid)&&identity(pair[1],pid,uid,gid));
 CHECK(option(pair[0],3,1)&&option(pair[0],30,0)&&option(pair[0],38,0)&&option(pair[0],39,1));
 int reuse=1;CHECK(S(208,pair[0],1,2,&reuse,4,0)==0&&option(pair[0],2,1));reuse=0;CHECK(S(208,pair[0],1,2,&reuse,4,0)==0&&option(pair[0],2,0));
 CHECK(S(25,pair[0],1,0,0,0,0)==1&&(S(25,pair[0],3,0,0,0,0)&0x800));
 long file=S(56,-100,"/probe",0,0,0,0);CHECK(file>=0);
 CHECK(S(62,file,16,0,0,0,0)==16);
 struct rights rights={20,1,1,(int)file,0};char byte='F';struct iov iov={&byte,1};struct msg msg={0,0,0,&iov,1,&rights,sizeof(rights),0,0};
 CHECK(S(211,pair[0],&msg,0x4000,0,0,0)==1&&closefd((int)file));
 rights.fd=-1;byte=0;CHECK(S(212,pair[1],&msg,0x40000000,0,0,0)==1&&byte=='F');
 CHECK(msg.capacity==24&&rights.length==20&&rights.level==1&&rights.type==1&&rights.fd>=0&&!(msg.flags&8));
 CHECK(S(25,rights.fd,1,0,0,0,0)==1&&S(62,rights.fd,0,1,0,0,0)==16);
 CHECK(closefd(rights.fd));
 /* Invalid descriptors must be refused before any payload is queued. */
 rights.fd=-1;msg.capacity=sizeof(rights);CHECK(S(211,pair[0],&msg,0x4000,0,0,0)==-9);
 char data;CHECK(S(63,pair[1],&data,1,0,0,0)==-11);
 /* No control space: received native descriptors must be closed, not leaked. */
 file=S(56,-100,"/probe",0,0,0,0);CHECK(file>=0);rights.fd=(int)file;msg.capacity=sizeof(rights);
 CHECK(S(211,pair[0],&msg,0x4000,0,0,0)==1&&closefd((int)file));
 msg.control=0;msg.capacity=0;CHECK(S(212,pair[1],&msg,0,0,0,0)==1&&(msg.flags&8)&&msg.capacity==0);
 long reused=S(56,-100,"/probe",0,0,0,0);CHECK(reused==file&&closefd((int)reused));
 /* Ancillary copyout failure must also return all installed descriptor slots. */
 file=S(56,-100,"/probe",0,0,0,0);CHECK(file>=0);rights.fd=(int)file;msg.control=&rights;msg.capacity=sizeof(rights);
 CHECK(S(211,pair[0],&msg,0x4000,0,0,0)==1&&closefd((int)file));
 msg.control=(void *)1;msg.capacity=sizeof(rights);CHECK(S(212,pair[1],&msg,0x40000000,0,0,0)==1&&(msg.flags&8)&&msg.capacity==0);
 reused=S(56,-100,"/probe",0,0,0,0);CHECK(reused==file&&closefd((int)reused));
 CHECK(closefd(pair[0])&&closefd(pair[1]));return 0;
}
static int batch_send(void)
{
 int pair[2];CHECK(S(199,1,0x80801,0,pair,0,0)==0);
 const unsigned flags=0x4040;
 CHECK(S(269,-1,0,0,flags,0,0)==-9);
 CHECK(S(269,pair[0],0,0,flags,0,0)==0);
 CHECK(S(269,pair[0],1,1,flags,0,0)==-14);
 CHECK(S(269,pair[0],0,0,0x80000000,0,0)==-22);

 struct iov iov[3]={{"A",1},{"BC",2},{"D",1}};
 struct mmsg batch[3]={
  {.message={.iov=&iov[0],.count=1},.length=99},
  {.message={.iov=&iov[1],.count=1},.length=99},
  {.message={.iov=&iov[2],.count=1},.length=99},
 };
 CHECK(S(269,pair[0],batch,2,flags,0,0)==2&&batch[0].length==1&&batch[1].length==2&&batch[2].length==99);
 char bytes[3];
 CHECK(S(63,pair[1],bytes,1,0,0,0)==1&&bytes[0]=='A');
 CHECK(S(63,pair[1],bytes,2,0,0,0)==2&&bytes[0]=='B'&&bytes[1]=='C');
 batch[1].message.iov=(void *)1;
 batch[1].length=99;
 CHECK(S(269,pair[0],batch,3,flags,0,0)==1&&batch[1].length==99&&batch[2].length==99);
 CHECK(S(63,pair[1],bytes,1,0,0,0)==1&&bytes[0]=='A');
 CHECK(S(63,pair[1],bytes,1,0,0,0)==-11);

 long file=S(56,-100,"/probe",0,0,0,0);CHECK(file>=0);
 struct rights rights={20,1,1,(int)file,0};
 batch[2].message.control=&rights;batch[2].message.capacity=sizeof(rights);
 CHECK(S(269,pair[0],&batch[2],1,flags,0,0)==1&&batch[2].length==1&&closefd((int)file));
 struct iov receive={bytes,1};
 struct msg message={.iov=&receive,.count=1,.control=&rights,.capacity=sizeof(rights)};
 rights.fd=-1;
 CHECK(S(212,pair[1],&message,0x40000000,0,0,0)==1&&bytes[0]=='D'&&rights.fd>=0);
 CHECK(S(25,rights.fd,1,0,0,0,0)==1&&closefd(rights.fd));

 const U page=16384;
 long mapping=S(222,0,page*2,3,0x22,-1,0);CHECK(mapping>0);
 struct msg *last_header=(void *)((U)mapping+page-sizeof(struct msg));
 *last_header=batch[0].message;
 CHECK(S(226,(U)mapping+page,page,1,0,0,0)==0);
 CHECK(S(269,pair[0],last_header,1,flags,0,0)==-14);
 CHECK(S(63,pair[1],bytes,1,0,0,0)==1&&bytes[0]=='A');
 CHECK(S(215,mapping,page*2,0,0,0,0)==0);

 static char big[1024*1024];
 iov[0]=(struct iov){big,sizeof(big)};
 batch[1].message.iov=&iov[1];
 CHECK(S(269,pair[0],batch,2,flags,0,0)==1&&batch[0].length>0&&batch[0].length<sizeof(big)&&batch[1].length==99);
 CHECK(closefd(pair[0])&&closefd(pair[1]));
 return 0;
}
static int listening(void)
{
 struct addr address={1,"/bus"};long listener=S(198,1,0x80801,0,0,0,0);CHECK(listener>=0);
 CHECK(option((int)listener,30,0)&&S(200,listener,&address,7,0,0,0)==0&&S(201,listener,8,0,0,0,0)==0&&option((int)listener,30,1));
 CHECK(S(242,listener,0,0,0,0,0)==-11&&S(242,listener,0,0,1,0,0)==-22);
 long ep=S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);struct event event={1,0,0x12345678};CHECK(S(21,ep,1,listener,&event,0,0)==0);
 long slot=S(56,-100,"/probe",0,0,0,0);CHECK(slot>=0&&closefd((int)slot));
 int pid=(int)S(172,0,0,0,0,0,0);unsigned uid=(unsigned)S(174,0,0,0,0,0,0),gid=(unsigned)S(176,0,0,0,0,0,0);
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){
  CHECK(closefd((int)listener)&&closefd((int)ep));
  long first=S(198,1,1,0,0,0,0);CHECK(first>=0&&S(203,first,&address,7,0,0,0)==0&&closefd((int)first));
  long client=S(198,1,0x80001,0,0,0,0);CHECK(client>=0);
  CHECK(S(203,client,&address,7,0,0,0)==0&&identity((int)client,pid,uid,gid));
  struct iov pieces[2]={{"AB",2},{"CD",2}};struct msg msg={0,0,0,pieces,2,0,0,0,0};
  CHECK(S(211,client,&msg,0x4000,0,0,0)==4&&S(210,client,1,0,0,0,0)==0);
  char reply=0;CHECK(S(63,client,&reply,1,0,0,0)==1&&reply=='R');CHECK(closefd((int)client));
  client=S(198,1,1,0,0,0,0);CHECK(client>=0&&S(203,client,&address,7,0,0,0)==0&&S(64,client,"X",1,0,0,0)==1&&closefd((int)client));
  S(94,0,0,0,0,0,0);return 204;
 }
 CHECK(S(22,ep,&event,1,2000,0,0)==1&&(event.events&1)&&event.data==0x12345678);
 unsigned badsize=sizeof(struct addr);CHECK(S(242,listener,(void *)1,&badsize,0x80800,0,0)==-14);
 long reused=S(56,-100,"/probe",0,0,0,0);CHECK(reused==slot&&closefd((int)reused));
 CHECK(S(22,ep,&event,1,2000,0,0)==1);
 struct addr peer={0};unsigned size=sizeof(peer);long accepted=S(242,listener,&peer,&size,0x80800,0,0);CHECK(accepted>=0&&size==2&&peer.family==1);
 CHECK(S(25,accepted,1,0,0,0,0)==1&&(S(25,accepted,3,0,0,0,0)&0x800));
 CHECK(identity((int)accepted,(int)child,uid,gid)&&option((int)accepted,30,0));
 /* The client has queued data before its write-half closes. */
 char bytes[4]={0};long n;do{n=S(207,accepted,bytes,2,2|0x40,0,0);}while(n==-11);CHECK(n==2&&bytes[0]=='A'&&bytes[1]=='B');
 CHECK(S(63,accepted,bytes,1,0,0,0)==1&&bytes[0]=='A');
 struct iov pieces[2]={{bytes,1},{bytes+1,2}};struct msg msg={0,0,0,pieces,2,0,0,0,0};
 CHECK(S(212,accepted,&msg,0,0,0,0)==3&&bytes[0]=='B'&&bytes[1]=='C'&&bytes[2]=='D');
 do{n=S(63,accepted,bytes,1,0,0,0);}while(n==-11);CHECK(n==0);
 CHECK(S(64,accepted,"R",1,0,0,0)==1);
 CHECK(S(22,ep,&event,1,2000,0,0)==1);long legacy=S(202,listener,0,0,0,0,0);CHECK(legacy>=0&&S(25,legacy,1,0,0,0,0)==0&&!(S(25,legacy,3,0,0,0,0)&0x800));
 CHECK(S(63,legacy,bytes,1,0,0,0)==1&&bytes[0]=='X'&&closefd((int)legacy));
 int status=0;CHECK(S(260,child,&status,0,0,0,0)==child&&status==0);
 CHECK(identity((int)accepted,(int)child,uid,gid));
 CHECK(closefd((int)accepted)&&closefd((int)ep)&&closefd((int)listener)&&S(35,-100,"/bus",0,0,0,0)==0);return 0;
}
void _start(void)
{
 int status=peer_groups();if(!status)status=transfer();if(!status)status=batch_send();if(!status)status=listening();
 if(!status){static const char pass[]="LINUX_SERVICE_STREAM_IPC_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);}
 S(94,status,0,0,0,0,0);for(;;){}
}
