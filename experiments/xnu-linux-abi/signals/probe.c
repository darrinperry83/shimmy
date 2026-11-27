/* Identical freestanding Linux ELF exercises real kernel signal delivery. */
#include "abi.h"
typedef unsigned long u64;
static long sc(u64 n,u64 a,u64 b,u64 c,u64 d)
{
 register u64 x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=0,x5 __asm__("x5")=0,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;
}
#define SC(n,a,b,c,d) sc(n,(u64)(a),(u64)(b),(u64)(c),(u64)(d))
#define CHECK(e) do{if(!(e)){static const char m[]="SIGNALS_CHECK " #e "\n";SC(64,2,m,sizeof(m)-1,0);return 201;}}while(0)
struct action {u64 handler,flags,restorer,mask;};
static volatile unsigned delivered,nested,failed,on_alternate;
static volatile u64 expected_mask,expected_extra,live_extra;
static char *program_path;
#define EXTRA_BITS ((1ULL<<63)|(1ULL<<40)|(1ULL<<29)|(1ULL<<15))
#define ACTION_EXTRA (1ULL<<61)
static unsigned char alternate[16384] __attribute__((aligned(16)));
extern void restorer(void);
static void second(int signal)
{if(signal!=12)failed=1;nested++;}
static void first(int signal,void *raw,struct rd_sig_ucontext *context)
{
 u64 current=0;int *info=raw;
 if(on_alternate){
  struct rd_sig_stack observed={},disable={.flags=2};
  u64 here=(u64)&observed;
  if(here<(u64)alternate||here>=(u64)alternate+sizeof(alternate))failed=6;
  if(SC(132,0,&observed,0,0)||observed.flags!=1||SC(132,&disable,0,0,0)!=-1)failed=7;
 }
 if(signal!=10||info[0]!=10||!context||context->machine.reserved[0]!=1)failed=2;
 if(SC(135,0,0,&current,8)||!(current&(1ULL<<9)))failed=3;
 if((context->mask&(1ULL<<9))!=expected_mask)failed=4;
 if((context->mask&(EXTRA_BITS|ACTION_EXTRA))!=expected_extra||(current&(EXTRA_BITS|ACTION_EXTRA))!=live_extra)failed=8;
 if(SC(129,SC(172,0,0,0,0),12,0,0))failed=5;
 delivered++;
 __asm__ volatile("movi v9.16b,#0xa5":::"v9");
}
static void diagnostic(long value)
{
 char bytes[24];unsigned n=0;u64 positive=value<0?-value:value;
 do{bytes[n++]='0'+positive%10;positive/=10;}while(positive);
 if(value<0)SC(64,2,"-",1,0);while(n)SC(64,2,&bytes[--n],1,0);SC(64,2,"\n",1,0);
}
static int interrupted_read(int restart)
{
 struct action action={(u64)first,4|(restart?0x10000000:0),0,0};
 CHECK(SC(134,10,&action,0,8)==0);
 int descriptors[2];CHECK(SC(59,descriptors,0x80000,0,0)==0);
 long parent=SC(172,0,0,0,0),child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){
  CHECK(SC(57,descriptors[0],0,0,0)==0);
  struct {long sec,nsec;} pause={0,100000000};CHECK(SC(73,0,0,&pause,0)==0);
  CHECK(SC(129,parent,10,0,0)==0);pause.sec=0;pause.nsec=100000000;CHECK(SC(73,0,0,&pause,0)==0);
  CHECK(SC(64,descriptors[1],"R",1,0)==1);SC(94,0,0,0,0);for(;;){}
 }
 CHECK(SC(57,descriptors[1],0,0,0)==0);char byte=0;
 long got=SC(63,descriptors[0],&byte,1,0);
 if(!restart){CHECK(got==-4);got=SC(63,descriptors[0],&byte,1,0);}
 if(got!=1||byte!='R'||failed){const char message[]="READ_RESTART_DIAGNOSTIC mode,result,handler_failure\n";SC(64,2,message,sizeof(message)-1,0);diagnostic(restart);diagnostic(got);diagnostic(failed);}
 CHECK(got==1&&byte=='R'&&!failed&&SC(57,descriptors[0],0,0,0)==0);
 int status=-1;CHECK(SC(260,child,&status,0,0)==child&&status==0);return 0;
}
static int suspend_mask(void)
{
 u64 blocked=1ULL<<9,previous=0,temporary=0,observed=0;
 CHECK(SC(135,0,&blocked,&previous,8)==0);expected_mask=blocked;
 long parent=SC(172,0,0,0,0),child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){struct {long sec,nsec;} delay={0,100000000};CHECK(SC(73,0,0,&delay,0)==0);
  CHECK(SC(129,parent,10,0,0)==0);SC(94,0,0,0,0);for(;;){} }
 CHECK(SC(133,&temporary,8,0,0)==-4);
 CHECK(SC(135,0,0,&observed,8)==0&&observed==(previous|blocked)&&!failed);
 CHECK(SC(135,2,&previous,0,8)==0);expected_mask=0;
 int status=-1;CHECK(SC(260,child,&status,0,0)==child&&status==0);return 0;
}
extern long register_check(long);
static int full_mask(void)
{
 u64 mask=EXTRA_BITS,observed=0;struct action one={(u64)first,4,0,ACTION_EXTRA},old={};
 CHECK(SC(135,2,&mask,0,8)==0&&SC(135,0,0,&observed,8)==0&&observed==mask);
 CHECK(SC(134,10,&one,0,8)==0&&SC(134,10,0,&old,8)==0&&old.mask==ACTION_EXTRA);
 expected_extra=EXTRA_BITS;live_extra=EXTRA_BITS|ACTION_EXTRA;
 CHECK(SC(129,SC(172,0,0,0,0),10,0,0)==0&&!failed);
 CHECK(SC(135,0,0,&observed,8)==0&&observed==EXTRA_BITS);
 long child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){
  CHECK(SC(135,0,0,&observed,8)==0&&observed==EXTRA_BITS);
  char *argv[]={program_path,"mask-exec",0};SC(221,program_path,argv,0,0);SC(94,202,0,0,0);for(;;){}
 }
 int status=-1;CHECK(SC(260,child,&status,0,0)==child&&status==0);
 /* The temporary suspend mask omits the high bits; its saved frame and
  * sigreturn must nevertheless restore the full pre-suspend mask. */
 one.mask=0;CHECK(SC(134,10,&one,0,8)==0);live_extra=0;
 CHECK(suspend_mask()==0);expected_extra=live_extra=0;mask=0;
 CHECK(SC(135,2,&mask,0,8)==0);return 0;
}
int signal_main(u64 *entry_stack)
{
 program_path=(char *)entry_stack[1];
 if(entry_stack[0]==2){u64 mask=0;CHECK(SC(135,0,0,&mask,8)==0&&mask==EXTRA_BITS);return 0;}

 struct action one={(u64)first,4|0x04000000,(u64)restorer,0};
 struct action two={(u64)second,0,0,0},old={};
 CHECK(SC(134,10,1,0,8)==-14);
 CHECK(SC(134,10,&one,&old,8)==0&&old.handler==0);
 CHECK(SC(134,12,&two,0,8)==0);
 CHECK(SC(134,10,0,&old,8)==0&&old.handler==(u64)first&&old.restorer==(u64)restorer);
 CHECK(register_check(SC(172,0,0,0,0))==0);
 CHECK(delivered==1&&nested==1&&!failed);
 u64 mask=1ULL<<9;
 CHECK(SC(135,0,&mask,0,8)==0);
 CHECK(SC(129,SC(172,0,0,0,0),10,0,0)==0&&delivered==1);
 CHECK(SC(135,1,&mask,0,8)==0&&delivered==2&&nested==2&&!failed);
 /* No SA_RESTORER: Linux uses its vDSO; XNU uses a native-map RX stub. */
 one.flags=4;one.restorer=0;CHECK(SC(134,10,&one,0,8)==0);
 CHECK(SC(129,SC(172,0,0,0,0),10,0,0)==0&&delivered==3&&nested==3&&!failed);
 struct rd_sig_stack stack={(u64)alternate,0,0,sizeof(alternate)},observed={};
 CHECK(SC(132,1,0,0,0)==-14&&SC(132,0,1,0,0)==-14);
 CHECK(SC(132,0,&observed,0,0)==0&&observed.flags==2);
 stack.size=1;CHECK(SC(132,&stack,0,0,0)==-12);stack.size=sizeof(alternate);
 CHECK(SC(132,&stack,0,0,0)==0);on_alternate=1;one.flags=4|0x08000000;
 CHECK(SC(134,10,&one,0,8)==0&&SC(129,SC(172,0,0,0,0),10,0,0)==0);
 CHECK(delivered==4&&nested==4&&!failed);on_alternate=0;
 CHECK(SC(132,0,&observed,0,0)==0&&observed.flags==0&&observed.sp==(u64)alternate&&observed.size==sizeof(alternate));
 stack.flags=2;CHECK(SC(132,&stack,0,0,0)==0);
 CHECK(interrupted_read(0)==0&&interrupted_read(1)==0&&suspend_mask()==0&&full_mask()==0);
 long child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){SC(139,0,0,0,0);SC(94,99,0,0,0);for(;;){}}
 int status=0;CHECK(SC(260,child,&status,0,0)==child&&(status&0x7f)==11);
 const char pass[]="LINUX_SIGNAL_FRAME_CORE_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global restorer\nrestorer:\nmov x8,#139\nsvc #0\nbrk #0\n"
 ".global register_check\nregister_check:\nstp x19,x30,[sp,#-32]!\nstr d9,[sp,#16]\n"
 "mov x19,#0x123\nmovi v9.16b,#0x5a\nmov x1,#10\nmov x2,#0\nmov x3,#0\nmov x4,#0\nmov x5,#0\nmov x8,#129\nsvc #0\n"
 "cmp x19,#0x123\nb.ne 1f\numov x9,v9.d[1]\nmov x10,#0x5a5a\nmovk x10,#0x5a5a,lsl #16\nmovk x10,#0x5a5a,lsl #32\nmovk x10,#0x5a5a,lsl #48\ncmp x9,x10\nb.ne 1f\nmov x0,#0\nb 2f\n1: mov x0,#1\n2: ldr d9,[sp,#16]\nldp x19,x30,[sp],#32\nret\n"
 ".global _start\n_start:\nmov x0,sp\nbl signal_main\nmov x8,#94\nsvc #0\nb .\n");
