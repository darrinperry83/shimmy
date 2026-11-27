#include "../signals/abi.h"
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="SELF_SIGNAL_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
struct action{U handler,flags,restorer,mask;};
struct record{unsigned signal;int error,code;unsigned pid,uid;char rest[108];};
_Static_assert(sizeof(struct record)==128,"signalfd ABI");
static volatile unsigned caught,bad;
static long self,uid;
extern void restorer(void);
static void handler(int signal,int *info,struct rd_sig_ucontext *context)
{if(signal!=10||info[0]!=10||info[1]||info[2]!=-6||info[4]!=self||info[5]!=uid||!context)bad=1;caught++;}
int probe(void)
{
 self=S(172,0,0,0,0,0,0);uid=S(174,0,0,0,0,0,0);long tid=S(178,0,0,0,0,0,0);
 CHECK(self==tid&&S(131,self,tid,0,0,0,0)==0);
 CHECK(S(131,0,tid,0,0,0,0)==-22&&S(131,self,0,0,0,0,0)==-22);
 CHECK(S(131,-1,tid,10,0,0,0)==-22&&S(131,self,tid,65,0,0,0)==-22&&S(131,self,tid,-1,0,0,0)==-22);
 U mask=1UL<<9,old=0,pending=0;
 CHECK(S(135,0,&mask,&old,8,0,0)==0);
 long fd=S(74,-1,&mask,8,0x80800,0,0);CHECK(fd>=0);
 CHECK(S(131,self,tid,10,0,0,0)==0&&S(131,self,tid,10,0,0,0)==0);
 CHECK(S(136,&pending,8,0,0,0,0)==0&&(pending&mask)==mask);
 struct record record={};CHECK(S(63,fd,&record,128,0,0,0)==128);
 CHECK(record.signal==10&&record.code==-6&&record.pid==self&&record.uid==uid);
 CHECK(S(63,fd,&record,128,0,0,0)==-11&&S(57,fd,0,0,0,0,0)==0);
 struct action action={(U)handler,0x4000004,(U)restorer,0};
 CHECK(S(134,10,&action,0,8,0,0)==0&&S(135,2,&old,0,8,0,0)==0);
 CHECK(S(131,self,tid,10,0,0,0)==0&&caught==1&&!bad);
 action.handler=1;CHECK(S(134,10,&action,0,8,0,0)==0);
 CHECK(S(131,self,tid,10,0,0,0)==0&&caught==1);
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){long me=S(172,0,0,0,0,0,0);S(131,me,me,6,0,0,0);return 202;}
 int status=0;CHECK(S(260,child,&status,0,0,0,0)==child&&(status&127)==6);
#ifdef RD_SELF_SIGNAL_CONSTRAINTS
 CHECK(S(131,self+1000,tid,0,0,0,0)==-95&&S(131,self,tid+1000,0,0,0,0)==-95);
 CHECK(S(131,self,tid,16,0,0,0)==-95);
 static const char boundary[]="XNU_SELF_SIGNAL_BOUNDARIES_PASS\n";S(64,1,boundary,sizeof(boundary)-1,0,0,0);
#endif
 static const char pass[]="LINUX_SELF_SIGNAL_CORE_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);return 0;
}
__asm__(".text\n.global restorer\nrestorer:\nmov x8,#139\nsvc #0\nb .\n.global _start\n_start:\nbl probe\nmov x8,#94\nsvc #0\nb .\n");
