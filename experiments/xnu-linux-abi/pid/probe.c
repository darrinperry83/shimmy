/* Same Linux ELF on reference Linux and the XNU PID view. */
typedef unsigned long u64;
static long sc(u64 n,u64 a,u64 b,u64 c,u64 d,u64 e,u64 f){
 register u64 x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c;
 register u64 x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;
}
#define SC(n,a,b,c,d) sc(n,(u64)(a),(u64)(b),(u64)(c),(u64)(d),0,0)
#define CHECK(e) do{if(!(e)){static const char m[]="PID_CHECK " #e "\n";SC(64,2,m,sizeof(m)-1,0);return stage;}}while(0)
static long parse(const char *p){long n=0;while(*p>='0'&&*p<='9')n=n*10+*p++-'0';return n;}
static int eq(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int readnum(int fd,long *n){return SC(63,fd,n,sizeof(*n),0)==sizeof(*n);}
static int writenum(int fd,long n){return SC(64,fd,&n,sizeof(n),0)==sizeof(n);}
struct info{int signo,error,code,pad,pid;unsigned uid;int status,pad2;long utime,stime;u64 spare[10];};
struct siginfo{unsigned signo;int error,code;unsigned pid,uid;unsigned char spare[108];};
_Static_assert(sizeof(struct siginfo)==128,"signalfd ABI");
static volatile unsigned clear_tid;

long probe_main(u64 *initial){
 int stage=180;char **argv=(char **)(initial+1);
 if(initial[0]==2&&eq(argv[1],"manager")){
  CHECK(SC(172,0,0,0,0)==1&&SC(173,0,0,0,0)==0);
  static const char entry[]="LINUX_PID1_MANAGER_ENTRY_PASS\n";SC(64,1,entry,sizeof(entry)-1,0);
  char *args[]={"/usr/lib/systemd/systemd","--system","--log-target=console","--log-level=debug","--log-color=no",0},*env[]={0};
  SC(221,args[0],args,env,0);CHECK(0);
 }
 CHECK(initial[0]==6);
 long alias=parse(argv[1]),outsider=parse(argv[2]);
 CHECK(SC(172,0,0,0,0)==1&&SC(173,0,0,0,0)==0);
 CHECK(SC(178,0,0,0,0)==1&&SC(96,&clear_tid,0,0,0)==1);
 if(SC(156,0,0,0,0)!=1)CHECK(SC(157,0,0,0,0)==1);
 CHECK(SC(155,0,0,0,0)==1&&SC(155,1,0,0,0)==1&&SC(156,1,0,0,0)==1);
 CHECK(SC(157,0,0,0,0)==-1); /* Already a native session leader. */
 CHECK(SC(129,1,0,0,0)==0&&SC(129,alias,0,0,0)==-3&&SC(129,outsider,0,0,0)==-3);
 CHECK(SC(155,alias,0,0,0)==-3&&SC(156,alias,0,0,0)==-3&&SC(155,outsider,0,0,0)==-3);
 CHECK(SC(155,-1,0,0,0)==-3&&SC(156,-1,0,0,0)==-3&&SC(154,-1,0,0,0)==-22&&SC(261,-1,7,0,0)==-3);
 u64 first_limit[2],second_limit[2];
 CHECK(SC(261,1,7,0,first_limit)==0&&SC(261,0,7,0,second_limit)==0);
 CHECK(first_limit[0]==second_limit[0]&&first_limit[1]==second_limit[1]);
 CHECK(SC(261,alias,7,0,first_limit)==-3&&SC(261,outsider,7,0,first_limit)==-3);
 CHECK(SC(129,1,0,0,0)==0&&SC(129,alias,0,0,0)==-3&&SC(129,outsider,0,0,0)==-3);
 CHECK(SC(155,alias,0,0,0)==-3&&SC(156,alias,0,0,0)==-3);
 struct info event;
 CHECK(sc(95,1,alias,(u64)&event,5,0,0)==-10);
 u64 first[2],second[2];CHECK(SC(261,0,7,0,first)==0&&SC(261,1,7,0,second)==0);
 CHECK(first[0]==second[0]&&first[1]==second[1]);
 CHECK(SC(261,alias,7,0,second)==-3);
 CHECK(SC(154,0,-1,0,0)==-22);

 stage=181;int report[2],release[2];CHECK(SC(59,report,0,0,0)==0&&SC(59,release,0,0,0)==0);
 long child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){
  SC(57,report[0],0,0,0);SC(57,release[1],0,0,0);
  long self=SC(172,0,0,0,0);CHECK(self>1&&SC(173,0,0,0,0)==1);
  CHECK(SC(156,0,0,0,0)==1&&SC(155,1,0,0,0)==1&&SC(156,1,0,0,0)==1);
  CHECK(SC(154,0,0,0,0)==0&&SC(155,0,0,0,0)==self&&writenum(report[1],self));
  long token;CHECK(readnum(release[0],&token)&&token==55);
  CHECK(SC(155,0,0,0,0)==1&&SC(156,0,0,0,0)==1);return 39;
 }
 SC(57,report[1],0,0,0);SC(57,release[0],0,0,0);long ready;
 CHECK(child>1&&readnum(report[0],&ready)&&ready==child);
 CHECK(SC(155,child,0,0,0)==child&&SC(156,child,0,0,0)==1);
 CHECK(SC(154,0,-1,0,0)==-22);
 CHECK(SC(154,child,1,0,0)==0&&SC(155,child,0,0,0)==1);
 CHECK(writenum(release[1],55));int status=0;
 CHECK(SC(260,child,&status,0,0)==child&&status==(39<<8));
 SC(57,report[0],0,0,0);SC(57,release[1],0,0,0);

 stage=182;u64 mask=1UL<<9,old=0;CHECK(SC(135,0,&mask,&old,8)==0);
 long fd=SC(74,-1,&mask,8,0x80800);CHECK(fd>=0&&SC(129,1,10,0,0)==0);
 struct siginfo signal;CHECK(SC(63,fd,&signal,sizeof(signal),0)==sizeof(signal));
 CHECK(signal.signo==10&&signal.pid==1);
 CHECK(SC(57,fd,0,0,0)==0&&SC(135,2,&old,0,8)==0);
 static const char pass[]="LINUX_PID_IDENTITY_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);
 /* Exec the already-qualified full init lifecycle ELF without changing domain
  * identity. It checks waitid, orphan adoption, subreapers and signal metadata. */
 char *args[]={argv[3],eq(argv[4],"exit")?"exit-with-child":0,0},*env[]={0};
 SC(221,args[0],args,env,0);return 183;
}
__asm__(".text\n.global _start\n_start:\nmov x0,sp\nbl probe_main\nmov x8,#94\nsvc #0\nb .\n");
