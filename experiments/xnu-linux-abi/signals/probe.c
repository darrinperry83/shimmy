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
static volatile unsigned delivered,nested,failed;
extern void restorer(void);
static void second(int signal)
{if(signal!=12)failed=1;nested++;}
static void first(int signal,void *raw,struct rd_sig_ucontext *context)
{
 u64 current=0;int *info=raw;
 if(signal!=10||info[0]!=10||!context||context->machine.reserved[0]!=1)failed=2;
 if(SC(135,0,0,&current,8)||!(current&(1ULL<<9)))failed=3;
 if(context->mask&(1ULL<<9))failed=4;
 if(SC(129,SC(172,0,0,0,0),12,0,0))failed=5;
 delivered++;
 __asm__ volatile("movi v9.16b,#0xa5":::"v9");
}
extern long register_check(long);
int signal_main(void)
{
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
 const char pass[]="LINUX_SIGNAL_FRAME_CORE_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global restorer\nrestorer:\nmov x8,#139\nsvc #0\nbrk #0\n"
 ".global register_check\nregister_check:\nstp x19,x30,[sp,#-32]!\nstr d9,[sp,#16]\n"
 "mov x19,#0x123\nmovi v9.16b,#0x5a\nmov x1,#10\nmov x2,#0\nmov x3,#0\nmov x4,#0\nmov x5,#0\nmov x8,#129\nsvc #0\n"
 "cmp x19,#0x123\nb.ne 1f\numov x9,v9.d[1]\nmov x10,#0x5a5a\nmovk x10,#0x5a5a,lsl #16\nmovk x10,#0x5a5a,lsl #32\nmovk x10,#0x5a5a,lsl #48\ncmp x9,x10\nb.ne 1f\nmov x0,#0\nb 2f\n1: mov x0,#1\n2: ldr d9,[sp,#16]\nldp x19,x30,[sp],#32\nret\n"
 ".global _start\n_start:\nbl signal_main\nmov x8,#94\nsvc #0\nb .\n");
