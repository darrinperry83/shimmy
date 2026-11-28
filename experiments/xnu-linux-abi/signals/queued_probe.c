/* One raw Linux ELF: blocked signal queues, signalfd readiness and lifecycle. */
typedef unsigned long u64;
static long sc(u64 n,u64 a,u64 b,u64 c,u64 d,u64 e,u64 f){
 register u64 x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;
}
#define SC(n,a,b,c,d) sc(n,(u64)(a),(u64)(b),(u64)(c),(u64)(d),0,0)
#define CHECK(e) do{if(!(e)){static const char msg[]="QUEUED_SIGNALS_CHECK " #e "\n";SC(64,2,msg,sizeof(msg)-1,0);return 203;}}while(0)
#define BIT(n) (1ULL<<((n)-1))
struct event{unsigned bits,pad;u64 data;};
struct record{unsigned signo;int error,code;unsigned pid,uid;int fd;unsigned tid,band,overrun,trap;int status,value;u64 pointer,utime,stime,addr;unsigned short lsb,pad;int syscall;u64 call_addr;unsigned arch;char spare[28];};
_Static_assert(sizeof(struct record)==128,"Linux signalfd record");
static struct record records[5];
static int closefd(long fd){return SC(57,fd,0,0,0)==0;}
static void digits(char *out,long number){char tmp[24];unsigned n=0;do{tmp[n++]=(char)('0'+number%10);number/=10;}while(number);for(unsigned i=0;i<n;i++)out[i]=tmp[n-i-1];out[n]=0;}
static long parse(const char *p){long n=0;while(*p>='0'&&*p<='9')n=n*10+*p++-'0';return n;}
static long send(long pid,unsigned signal){return SC(129,pid,signal,0,0);}
static int timed_wait(void)
{
 u64 saved=0,mask=BIT(15)|BIT(34);
 CHECK(SC(135,0,&mask,&saved,8)==0);
 const struct {long sec,nsec;} immediate={0,0},delay={0,50000000},limit={2,0};
 struct {int signal,error,code,pad,pid;unsigned uid;char reserved[104];} info={};
 CHECK(SC(137,&mask,0,&immediate,7)==-22);
 CHECK(SC(137,&mask,&info,&immediate,8)==-11);
 long self=SC(172,0,0,0,0);
 CHECK(send(self,34)==0&&send(self,15)==0);
 CHECK(SC(137,&mask,&info,&immediate,8)==15&&info.signal==15&&info.code==0&&info.pid==self);
 CHECK(SC(137,&mask,&info,&immediate,8)==34&&info.signal==34&&info.pid==self);
 CHECK(SC(137,&mask,0,&delay,8)==-11);
 long child=SC(220,17,0,0,0);
 CHECK(child>=0);
 if(!child){
  CHECK(SC(73,0,0,&delay,0)==0&&send(self,15)==0);
  SC(94,0,0,0,0);for(;;){}
 }
 CHECK(SC(137,&mask,&info,&limit,8)==15&&info.signal==15&&info.pid==child);
 int status=-1;
 CHECK(SC(260,child,&status,0,0)==child&&status==0);
 CHECK(SC(135,2,&saved,0,8)==0);
 return 0;
}
int queued_main(u64 *stack){
 long self=SC(172,0,0,0,0),uid=SC(174,0,0,0,0);
 if(stack[0]==4){
  long fd=parse((char *)stack[3]),release=parse((char *)stack[4]);char byte=0;
  CHECK(SC(63,release,&byte,1,0)==1&&byte=='R'&&closefd(release));
  unsigned rt=0,marker=0;long got;
  while((got=SC(63,fd,records,sizeof(records),0))>0){CHECK(got%128==0);
   for(long i=0;i<got/128;i++){
    if(records[i].signo==34){CHECK(records[i].pid==(unsigned)SC(173,0,0,0,0));rt++;}
    else{CHECK(records[i].signo==64&&records[i].pid==(unsigned)self);marker++;}
   }
  }
  CHECK(got==-11&&rt==40&&marker==1&&closefd(fd));return 0;
 }
 if(stack[0]==3){
  long fd=parse((char *)stack[3]);u64 mask=0;CHECK(SC(135,0,0,&mask,8)==0&&(mask&BIT(64)));
  CHECK(SC(63,fd,records,128,0)==128&&records[0].signo==64&&records[0].pid==(unsigned)self&&records[0].uid==(unsigned)uid);
  CHECK(SC(63,fd,records,128,0)==-11&&closefd(fd));return 0;
 }
 CHECK(timed_wait()==0);
 u64 mask=BIT(16)|BIT(30)|BIT(34)|BIT(64);CHECK(SC(135,0,&mask,0,8)==0);
 long fd=SC(74,-1,&mask,8,0x800),ep=SC(20,0x80000,0,0,0);CHECK(fd>=0&&ep>=0);
 CHECK(SC(63,fd,records,127,0)==-22&&SC(63,fd,records,128,0)==-11);
 if(stack[0]==2){u64 unblocked=mask&~BIT(64),observed=0;
  CHECK(send(self,64)==0&&SC(135,2,&unblocked,0,8)==-95&&SC(133,&unblocked,8,0,0)==-95);
  CHECK(SC(135,0,0,&observed,8)==0&&observed==mask&&SC(63,fd,records,128,0)==128&&records[0].signo==64);
  CHECK(send(self,33)==-95&&send(0,64)==-95);
  static const char bounded[]="XNU_QUEUED_SIGNAL_UNSUPPORTED_CONTROLS_PASS\n";CHECK(SC(64,1,bounded,sizeof(bounded)-1,0)==sizeof(bounded)-1);
 }
 struct event event={1,0,0x12345678},ready={};CHECK(SC(21,ep,1,fd,&event)==0&&SC(22,ep,&ready,1,0)==0);
 CHECK(send(self,64)==0&&send(self,34)==0&&send(self,30)==0&&send(self,30)==0&&send(self,16)==0&&send(self,16)==0&&send(self,34)==0);
 CHECK(SC(22,ep,&ready,1,0)==1&&ready.bits==1&&ready.data==event.data);
 CHECK(SC(63,fd,records,sizeof(records),0)==sizeof(records));unsigned expected[]={16,30,34,34,64};
 for(unsigned i=0;i<5;i++)CHECK(records[i].signo==expected[i]&&records[i].error==0&&records[i].code==0&&records[i].pid==(unsigned)self&&records[i].uid==(unsigned)uid);
 CHECK(SC(22,ep,&ready,1,0)==0&&SC(63,fd,records,128,0)==-11);
 u64 hidden=mask&~BIT(34);CHECK(SC(74,fd,&hidden,8,0)==fd&&send(self,34)==0&&SC(22,ep,&ready,1,0)==0);
 CHECK(SC(74,fd,&mask,8,0)==fd&&SC(22,ep,&ready,1,0)==1&&SC(63,fd,records,128,0)==128&&records[0].signo==34);
 /* A peer's delayed post wakes an already sleeping epoll subscriber. */
 long sender=SC(220,17,0,0,0);CHECK(sender>=0);
 if(!sender){struct {long sec,nsec;} delay={0,100000000};CHECK(SC(73,0,0,&delay,0)==0&&send(self,64)==0);SC(94,0,0,0,0);for(;;){}}
 CHECK(SC(22,ep,&ready,1,2000)==1&&ready.bits==1&&ready.data==event.data);
 CHECK(SC(63,fd,records,128,0)==128&&records[0].signo==64&&records[0].pid==(unsigned)sender);
 int sender_status=-1;CHECK(SC(260,sender,&sender_status,0,0)==sender&&sender_status==0);
 CHECK(closefd(ep));
 /* A signalfd inherited by fork consumes each reader's own pending signals. */
 CHECK(send(self,34)==0);long child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){long me=SC(172,0,0,0,0);CHECK(SC(63,fd,records,128,0)==-11&&send(me,34)==0&&SC(63,fd,records,128,0)==128&&records[0].pid==(unsigned)me);SC(94,0,0,0,0);for(;;){}}
 int status=-1;CHECK(SC(260,child,&status,0,0)==child&&status==0&&SC(63,fd,records,128,0)==128&&records[0].pid==(unsigned)self);
 /* Successful exec preserves pending signals and non-CLOEXEC signalfds. */
 child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){CHECK(send(SC(172,0,0,0,0),64)==0);char number[24];digits(number,fd);char *path=(char *)stack[1],*argv[]={path,"exec",number,0};SC(221,path,argv,0,0);SC(94,204,0,0,0);for(;;){}}
 CHECK(SC(260,child,&status,0,0)==child&&status==0&&SC(63,fd,records,128,0)==-11&&closefd(fd));
 /* Send across repeated exec transitions, then release the new image to
  * drain its queue. Every accepted send must survive the native handoff. */
 fd=SC(74,-1,&mask,8,0x800);CHECK(fd>=0);
 for(unsigned cycle=0;cycle<8;cycle++){
  int release[2];CHECK(SC(59,release,0,0,0)==0);child=SC(220,17,0,0,0);CHECK(child>=0);
  if(!child){
   CHECK(closefd(release[1])&&send(SC(172,0,0,0,0),64)==0);
   char descriptor[24],reader[24];digits(descriptor,fd);digits(reader,release[0]);
   char *path=(char *)stack[1],*argv[]={path,"race",descriptor,reader,0};SC(221,path,argv,0,0);SC(94,204,0,0,0);for(;;){}
  }
  CHECK(closefd(release[0]));
  for(unsigned i=0;i<40;i++){CHECK(send(child,34)==0);struct {long sec,nsec;} pause={0,1000000};CHECK(SC(73,0,0,&pause,0)==0);}
  CHECK(SC(64,release[1],"R",1,0)==1&&closefd(release[1]));
  CHECK(SC(260,child,&status,0,0)==child&&status==0);
 }
 CHECK(closefd(fd));
 static const char pass[]="LINUX_BLOCKED_SIGNAL_QUEUE_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nmov x0,sp\nbl queued_main\nmov x8,#94\nsvc #0\nb .\n");
