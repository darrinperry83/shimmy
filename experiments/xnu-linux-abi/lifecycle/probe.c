/* Parent-death contracts adapted from tests/guest_parent_death_signal.c.
 * Native process exit and reparenting must generate real pending signals. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="LIFECYCLE_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
static void leave(int status){S(94,status,0,0,0,0,0);for(;;){}}
struct ready {int child,parent;};
struct reply {int marker,child,parent;};
static int worker(int mode)
{
 int signal=-1;CHECK(S(167,2,&signal,0,0,0,0)==0&&signal==(mode==1?15:mode==2?0:mode==3?9:15));
 struct ready ready={(int)S(172,0,0,0,0,0,0),(int)S(173,0,0,0,0,0,0)};
 U mask=1UL<<14;long fd=-1;
 if(mode!=2&&mode!=3){CHECK(S(135,0,&mask,0,8,0,0)==0);fd=S(74,-1,&mask,8,0,0,0);CHECK(fd>=0);}
 CHECK(S(64,20,&ready,sizeof(ready),0,0,0)==sizeof(ready));
 int adopter=0;CHECK(S(63,22,&adopter,sizeof(adopter),0,0,0)==sizeof(adopter));
 CHECK(mode!=3); /* A real SIGKILL must terminate the worker before this point. */
 CHECK(S(173,0,0,0,0,0,0)==adopter);
 U pending=0;CHECK(S(136,&pending,8,0,0,0,0)==0);
 if(mode==2)CHECK(!(pending&mask));
 else{
  CHECK(pending&mask);unsigned info[32]={0};CHECK(S(63,fd,info,sizeof(info),0,0,0)==sizeof(info));
  CHECK(info[0]==15&&(int)info[2]==0&&(int)info[3]==ready.parent&&info[4]==0);
  CHECK(S(136,&pending,8,0,0,0,0)==0&&!(pending&mask));CHECK(S(57,fd,0,0,0,0,0)==0);
 }
 struct reply reply={mode==1?'E':mode==2?'C':'P',ready.child,ready.parent};
 CHECK(S(64,21,&reply,sizeof(reply),0,0,0)==sizeof(reply));return 0;
}
static int scenario(int mode)
{
 int ready[2],result[2],release[2],go[2];
 CHECK(S(59,ready,0,0,0,0,0)==0&&S(59,result,0,0,0,0,0)==0&&S(59,release,0,0,0,0,0)==0&&S(59,go,0,0,0,0,0)==0);
 CHECK(S(167,1,15,0,0,0,0)==0);
 long middle=S(220,17,0,0,0,0,0);CHECK(middle>=0);
 if(!middle){
  S(57,ready[0],0,0,0,0,0);S(57,result[0],0,0,0,0,0);S(57,release[1],0,0,0,0,0);S(57,go[1],0,0,0,0,0);
  int inherited=-1;CHECK(S(167,2,&inherited,0,0,0,0)==0&&inherited==0);CHECK(S(167,1,15,0,0,0,0)==0);
  long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){
   S(57,release[0],0,0,0,0,0);CHECK(S(167,2,&inherited,0,0,0,0)==0&&inherited==0);
   CHECK(S(24,ready[1],20,0,0,0,0)==20&&S(24,result[1],21,0,0,0,0)==21&&S(24,go[0],22,0,0,0,0)==22);
   S(57,ready[1],0,0,0,0,0);S(57,result[1],0,0,0,0,0);S(57,go[0],0,0,0,0,0);
   CHECK(S(167,1,mode==3?9:15,0,0,0,0)==0);if(mode==2)CHECK(S(167,1,0,0,0,0,0)==0);
   if(mode==1){
    U mask=1UL<<14;CHECK(S(135,0,&mask,0,8,0,0)==0);
    char *args[]={"/probe","E",0},*env[]={0};S(221,args[0],args,env,0,0,0);return 202;
   }
   leave(worker(mode));
  }
  S(57,ready[1],0,0,0,0,0);S(57,result[1],0,0,0,0,0);S(57,go[0],0,0,0,0,0);
  char byte;CHECK(S(63,release[0],&byte,1,0,0,0)==1);leave(0);
 }
 S(57,ready[1],0,0,0,0,0);S(57,result[1],0,0,0,0,0);S(57,release[0],0,0,0,0,0);S(57,go[0],0,0,0,0,0);
 struct ready child;CHECK(S(63,ready[0],&child,sizeof(child),0,0,0)==sizeof(child)&&child.parent==middle&&child.child>0);
 CHECK(S(64,release[1],"x",1,0,0,0)==1);S(57,release[1],0,0,0,0,0);
 int status=-1;CHECK(S(260,middle,&status,0,0,0,0)==middle&&status==0);
 if(mode!=3){
  int adopter=(int)S(172,0,0,0,0,0,0);CHECK(S(64,go[1],&adopter,sizeof(adopter),0,0,0)==sizeof(adopter));
  struct reply reply;CHECK(S(63,result[0],&reply,sizeof(reply),0,0,0)==sizeof(reply));
  CHECK(reply.child==child.child&&reply.parent==middle&&reply.marker==(mode==1?'E':mode==2?'C':'P'));
 }
 CHECK(S(260,child.child,&status,0,0,0,0)==child.child&&status==(mode==3?9:0));
 S(57,ready[0],0,0,0,0,0);S(57,result[0],0,0,0,0,0);S(57,go[1],0,0,0,0,0);
 CHECK(S(167,1,0,0,0,0,0)==0);return 0;
}
int life_main(U *stack)
{
 if(stack[0]>1&&((char **)(&stack[1]))[1][0]=='E')return worker(1);
 U initial=0;CHECK(S(136,&initial,9,0,0,0,0)==-22&&S(136,(void *)1,8,0,0,0,0)==-14&&S(136,(void *)1,0,0,0,0,0)==0&&S(136,&initial,8,0,0,0,0)==0&&initial==0);
 initial=~0UL;CHECK(S(136,&initial,7,0,0,0,0)==0&&initial==0xff00000000000000UL);
 int signal=-1;CHECK(S(167,1,65,0,0,0,0)==-22&&S(167,1,-1,0,0,0,0)==-22);
 CHECK(S(167,2,&signal,0,0,0,0)==0&&signal==0);
 CHECK(S(167,1,15,0,0,0,0)==0&&S(167,2,(void *)1,0,0,0,0)==-14&&S(167,2,&signal,0,0,0,0)==0&&signal==15);
 CHECK(S(167,1,0,0,0,0,0)==0&&S(167,36,1,0,0,0,0)==0);
#ifdef RD_LIFECYCLE_CONSTRAINTS
 CHECK(S(220,0x20011,0,0,0,0,0)==-22);
 CHECK(S(167,1,64,0,0,0,0)==-95&&S(167,2,&signal,0,0,0,0)==0&&signal==0);
 static const char boundary[]="XNU_LIFECYCLE_BOUNDARIES_PASS\n";S(64,1,boundary,sizeof(boundary)-1,0,0,0);
#endif
 /* Pending queries include the existing blocked virtual Linux signal queue. */
 U virtual_mask=(1UL<<15)|(1UL<<63),old_mask=0;
 CHECK(S(135,0,&virtual_mask,&old_mask,8,0,0)==0);
 long self=S(172,0,0,0,0,0,0);
 CHECK(S(129,self,16,0,0,0,0)==0&&S(129,self,64,0,0,0,0)==0);
 U virtual_pending=0;CHECK(S(136,&virtual_pending,8,0,0,0,0)==0&&virtual_pending==virtual_mask);
 unsigned char one=0;CHECK(S(136,&one,1,0,0,0,0)==0&&one==0);
 long virtual_fd=S(74,-1,&virtual_mask,8,0,0,0);CHECK(virtual_fd>=0);
 unsigned records[64]={0};CHECK(S(63,virtual_fd,records,sizeof(records),0,0,0)==sizeof(records)&&records[0]==16&&records[32]==64);
 CHECK(S(136,&virtual_pending,8,0,0,0,0)==0&&virtual_pending==0);
 CHECK(S(57,virtual_fd,0,0,0,0,0)==0&&S(135,2,&old_mask,0,8,0,0)==0);
 for(int mode=0;mode<4;mode++)CHECK(scenario(mode)==0);
 static const char pass[]="LINUX_PARENT_DEATH_CORE_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nmov x0,sp\nbl life_main\nmov x8,#94\nsvc #0\nb .\n");
