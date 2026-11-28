/* Run the prior qualified stream contract plus the prepared service primitives.
 * This freestanding ELF runs unchanged under Linux and the XNU personality. */
#define _start rd_previous_start
#include "stream_probe.c"
#undef _start
static int abstract_names(void)
{
 struct addr name={.family=1},out={0};for(unsigned i=1;i<108;i++)name.path[i]=(char)(i+1);name.path[19]=0;
 long listener=S(198,1,0x80001,0,0,0,0),other=S(198,1,1,0,0,0,0),dg=S(198,1,2,0,0,0,0);CHECK(listener>=0&&other>=0&&dg>=0);
 CHECK(S(200,listener,&name,sizeof(name),0,0,0)==0&&S(201,listener,8,0,0,0,0)==0);
 CHECK(S(200,other,&name,sizeof(name),0,0,0)==-98&&S(200,dg,&name,sizeof(name),0,0,0)==0);
 unsigned length=sizeof(out);CHECK(S(204,listener,&out,&length,0,0,0)==0&&length==sizeof(name));
 for(unsigned i=0;i<108;i++)CHECK(out.path[i]==name.path[i]);
 long client=S(198,1,1,0,0,0,0);CHECK(client>=0&&S(203,client,&name,sizeof(name)-1,0,0,0)==-111);
 long connected=S(203,client,&name,sizeof(name),0,0,0);
 if(connected){char hex[]="ABSTRACT_CONNECT=0000000000000000\n";for(unsigned i=0;i<16;i++)hex[17+i]="0123456789abcdef"[((U)connected>>(60-4*i))&15];S(64,2,hex,sizeof(hex)-1,0,0,0);}
 CHECK(connected==0);long accepted=S(242,listener,0,0,0x80000,0,0);CHECK(accepted>=0);
 length=sizeof(out);CHECK(S(205,client,&out,&length,0,0,0)==0&&length==sizeof(name));
 for(unsigned i=0;i<108;i++)CHECK(out.path[i]==name.path[i]);
 CHECK(S(64,client,"B",1,0,0,0)==1);char byte=0;CHECK(S(63,accepted,&byte,1,0,0,0)==1&&byte=='B');
 CHECK(closefd((int)listener)&&S(200,other,&name,sizeof(name),0,0,0)==0);
 CHECK(closefd((int)accepted)&&closefd((int)client)&&closefd((int)other)&&closefd((int)dg));
 static const char pass[]="LINUX_ABSTRACT_OPAQUE_STREAM_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);return 0;
}
static int credentials(void)
{
 int pair[2],enabled=1;CHECK(S(199,1,0x80001,0,pair,0,0)==0&&S(208,pair[1],1,16,&enabled,4,0)==0);
 int parent=(int)S(172,0,0,0,0,0,0);unsigned uid=(unsigned)S(174,0,0,0,0,0,0),gid=(unsigned)S(176,0,0,0,0,0,0);
 CHECK(identity(pair[1],parent,uid,gid));long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){CHECK(closefd(pair[1]));if(!uid)CHECK(S(149,65534,65534,65534,0,0,0)==0&&S(147,65534,65534,65534,0,0,0)==0);CHECK(S(64,pair[0],"C",1,0,0,0)==1);S(94,0,0,0,0,0,0);return 204;}
 CHECK(closefd(pair[0]));struct {U length;int level,type;struct cred cred;unsigned pad;} control={0};char byte=0;struct iov iov={&byte,1};struct msg message={0,0,0,&iov,1,&control,sizeof(control),0,0};
 CHECK(S(212,pair[1],&message,0x40000000,0,0,0)==1&&byte=='C'&&!(message.flags&8));
 CHECK(control.length==28&&control.level==1&&control.type==2&&control.cred.pid==child&&control.cred.uid==(uid?uid:65534)&&control.cred.gid==(uid?gid:65534));
 int status=-1;CHECK(S(260,child,&status,0,0,0,0)==child&&status==0&&identity(pair[1],parent,uid,gid)&&closefd(pair[1]));
 static const char pass[]="LINUX_STREAM_SEND_CREDENTIALS_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);return 0;
}
static int pidfd_transfer(unsigned type)
{
 int life[2],ready[2],pair[2];CHECK(S(59,life,0x80000,0,0,0,0)==0&&S(59,ready,0x80000,0,0,0,0)==0&&S(199,1,type|0x80000,0,pair,0,0)==0);
 long target=S(220,17,0,0,0,0,0);CHECK(target>=0);
 if(!target){char byte;CHECK(closefd(life[1])&&S(63,life[0],&byte,1,0,0,0)==1);S(94,0,0,0,0,0,0);return 204;}
 long pidfd=S(434,target,0,0,0,0,0);CHECK(pidfd>=0);long receiver=S(220,17,0,0,0,0,0);CHECK(receiver>=0);
 if(!receiver){
  CHECK(closefd((int)pidfd)&&closefd(pair[0])&&closefd(ready[0])&&closefd(life[0])&&closefd(life[1]));
  struct rights control={0};char byte=0;struct iov iov={&byte,1};struct msg message={0,0,0,&iov,1,&control,sizeof(control),0,0};
  CHECK(S(212,pair[1],&message,0x40000000,0,0,0)==1&&byte=='P'&&control.type==1&&control.level==1&&control.fd>=0&&!(message.flags&8));
  CHECK(S(25,control.fd,1,0,0,0,0)==1&&S(424,control.fd,0,0,0,0,0)==0);
  long ep=S(20,0x80000,0,0,0,0,0);struct event event={1,0,77};CHECK(ep>=0&&S(21,ep,1,control.fd,&event,0,0)==0&&S(22,ep,&event,1,0,0,0)==0);
  CHECK(S(64,ready[1],"R",1,0,0,0)==1&&S(22,ep,&event,1,3000,0,0)==1&&(event.events&1));
  CHECK(closefd(control.fd)&&closefd((int)ep));S(94,0,0,0,0,0,0);return 204;
 }
 CHECK(closefd(pair[1])&&closefd(ready[1])&&closefd(life[0]));struct rights control={20,1,1,(int)pidfd,0};char byte='P';struct iov iov={&byte,1};struct msg message={0,0,0,&iov,1,&control,sizeof(control),0,0};
 CHECK(S(211,pair[0],&message,0x4000,0,0,0)==1&&closefd((int)pidfd));CHECK(S(63,ready[0],&byte,1,0,0,0)==1&&byte=='R'&&S(64,life[1],"X",1,0,0,0)==1);
 int status=-1;CHECK(S(260,target,&status,0,0,0,0)==target&&status==0&&S(260,receiver,&status,0,0,0,0)==receiver&&status==0);
 CHECK(closefd(pair[0])&&closefd(ready[0])&&closefd(life[1]));return 0;
}
static int queues(void)
{
 int pair[2];CHECK(S(199,1,0x80001,0,pair,0,0)==0);long ep=S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);struct event event={0x2001,0,123};
 CHECK(S(21,ep,1,pair[1],&event,0,0)==0&&S(64,pair[0],"queue",5,0,0,0)==5);int count=-1;
 CHECK(S(29,pair[0],0x5411,&count,0,0,0)==0&&count>0&&S(29,pair[1],0x541b,&count,0,0,0)==0&&count==5);
 CHECK(S(210,pair[0],1,0,0,0,0)==0&&S(22,ep,&event,1,1000,0,0)==1&&(event.events&0x2001)==0x2001&&!(event.events&16));
 char bytes[8];CHECK(S(63,pair[1],bytes,sizeof(bytes),0,0,0)==5&&S(63,pair[1],bytes,sizeof(bytes),0,0,0)==0);
 CHECK(S(29,pair[0],0x5411,&count,0,0,0)==0&&count==0&&closefd(pair[0])&&closefd(pair[1])&&closefd((int)ep));return 0;
}

struct stamp {U length;int level,type;long seconds,fraction;};
struct clock_stamp {long seconds,nanoseconds;};
static long stamp_ns(long seconds,long nanoseconds)
{return seconds*1000000000L+nanoseconds;}

static int datagram_timestamps(void)
{
 enum {timestamp=29,timestampns=35,passcred=16};
 int pair[2],on=1,off=0;
 CHECK(S(199,1,0x80802,0,pair,0,0)==0&&option(pair[1],timestamp,0));
 CHECK(S(208,pair[1],1,timestamp,&on,4,0)==0&&option(pair[1],timestamp,1));
 CHECK(S(208,pair[1],1,passcred,&on,4,0)==0);
 struct clock_stamp before={0},after={0},pause={0,25000000};
 CHECK(S(113,0,&before,0,0,0,0)==0&&S(64,pair[0],"T",1,0,0,0)==1);
 CHECK(S(113,0,&after,0,0,0,0)==0&&S(101,&pause,0,0,0,0,0)==0);
 struct {struct stamp stamp;U cred_length;int level,type;struct cred cred;unsigned pad;} controls={0};
 char byte=0;struct iov iov={&byte,1};
 struct msg msg={0,0,0,&iov,1,&controls,sizeof(controls),0,0};
 CHECK(S(212,pair[1],&msg,2,0,0,0)==1&&byte=='T'&&msg.capacity==64&&!(msg.flags&8));
 struct stamp first=controls.stamp;
 CHECK(first.length==32&&first.level==1&&first.type==timestamp&&first.fraction>=0&&first.fraction<1000000);
 long ns=stamp_ns(first.seconds,first.fraction*1000);
 CHECK(ns+1000>=stamp_ns(before.seconds,before.nanoseconds)&&ns<=stamp_ns(after.seconds,after.nanoseconds));
 CHECK(controls.cred_length==28&&controls.level==1&&controls.type==2);
 CHECK(controls.cred.pid==S(172,0,0,0,0,0,0));
 CHECK(S(208,pair[1],1,timestampns,&on,4,0)==0&&option(pair[1],timestamp,0)&&option(pair[1],timestampns,1));
 CHECK(S(212,pair[1],&msg,0,0,0,0)==1&&byte=='T'&&msg.capacity==64&&!(msg.flags&8));
 CHECK(controls.stamp.type==timestampns&&controls.stamp.seconds==first.seconds&&controls.stamp.fraction/1000==first.fraction);
 CHECK(S(208,pair[1],1,passcred,&off,4,0)==0);
 CHECK(S(64,pair[0],"C",1,0,0,0)==1);
 msg.capacity=16;
 CHECK(S(212,pair[1],&msg,0,0,0,0)==1&&byte=='C'&&msg.capacity==16&&(msg.flags&8));
 CHECK(controls.stamp.length==16&&controls.stamp.type==timestampns);
 CHECK(S(208,pair[1],1,timestamp,&off,4,0)==0&&option(pair[1],timestampns,0));
 CHECK(S(64,pair[0],"L",1,0,0,0)==1&&S(208,pair[1],1,timestamp,&on,4,0)==0);
 msg.capacity=sizeof(controls);
 CHECK(S(212,pair[1],&msg,0,0,0,0)==1&&byte=='L'&&msg.capacity==32&&!(msg.flags&8));
 CHECK(controls.stamp.type==timestamp&&controls.stamp.seconds>=first.seconds);
 CHECK(S(64,pair[0],"N",1,0,0,0)==1&&S(208,pair[1],1,timestamp,&off,4,0)==0);
 msg.capacity=sizeof(controls);
 CHECK(S(212,pair[1],&msg,0,0,0,0)==1&&byte=='N'&&!msg.capacity&&!(msg.flags&8));
 CHECK(closefd(pair[0])&&closefd(pair[1]));
 static const char pass[]="LINUX_UNIX_DATAGRAM_TIMESTAMP_PASS\n";
 S(64,1,pass,sizeof(pass)-1,0,0,0);
 return 0;
}

void _start(void)
{
 int status=transfer();if(!status)status=listening();if(!status)status=abstract_names();if(!status)status=credentials();if(!status)status=pidfd_transfer(1);if(!status)status=pidfd_transfer(2);if(!status)status=queues();
 if(!status)status=datagram_timestamps();
 if(!status){static const char pass[]="LINUX_SERVICE_STREAM_IPC_PASS\nLINUX_NATIVE_SERVICE_PRIMITIVES_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);}
 S(94,status,0,0,0,0,0);for(;;){}
}
