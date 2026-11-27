/* Empty ambient capability set: no grant or Linux capability mutation. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="AMBIENT_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
static int probe(void)
{
 long uid=S(174,0,0,0,0,0,0),euid=S(175,0,0,0,0,0,0),gid=S(176,0,0,0,0,0,0),egid=S(177,0,0,0,0,0,0);
 CHECK(S(167,47,4,0,0,0,0)==0);
 for(unsigned cap=0;cap<=40;cap++){
  CHECK(S(167,47,1,cap,0,0,0)==0);
  CHECK(S(167,47,3,cap,0,0,0)==0);
  CHECK(S(167,47,1,cap,0,0,0)==0);
 }
 /* Inheritable capabilities start empty in both fixtures. */
 CHECK(S(167,47,2,0,0,0,0)==-1&&S(167,47,1,0,0,0,0)==0);
 CHECK(S(167,47,0,0,0,0,0)==-22&&S(167,47,5,0,0,0,0)==-22);
 CHECK(S(167,47,1,41,0,0,0)==-22&&S(167,47,1,-1,0,0,0)==-22);
 CHECK(S(167,47,3,41,0,0,0)==-22&&S(167,47,2,41,0,0,0)==-22);
 CHECK(S(167,47,1,0,1,0,0)==-22&&S(167,47,1,0,0,1,0)==-22);
 CHECK(S(167,47,3,0,1,0,0)==-22&&S(167,47,2,0,0,1,0)==-22);
 CHECK(S(167,47,4,1,0,0,0)==-22&&S(167,47,4,0,1,0,0)==-22&&S(167,47,4,0,0,1,0)==-22);
 CHECK(S(167,47,4,0,0,0,0)==0);
 CHECK(S(174,0,0,0,0,0,0)==uid&&S(175,0,0,0,0,0,0)==euid&&S(176,0,0,0,0,0,0)==gid&&S(177,0,0,0,0,0,0)==egid);
#ifdef RD_AMBIENT_CONSTRAINTS
 /* Querying ambient absence must not make other capability operations succeed. */
 CHECK(S(91,(void *)1,(void *)1,0,0,0,0)==-38&&S(90,(void *)1,(void *)1,0,0,0,0)==-38);
 CHECK(S(167,24,0,0,0,0,0)==-38);
 static const char boundary[]="XNU_AMBIENT_BOUNDARIES_PASS\n";S(64,1,boundary,sizeof(boundary)-1,0,0,0);
#endif
 static const char pass[]="LINUX_EMPTY_AMBIENT_CORE_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
void _start(void){int result=probe();S(94,result,0,0,0,0,0);for(;;){}}
