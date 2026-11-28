/* Same raw ELF on Linux and XNU: real queue readiness and fd-close teardown. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f){register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(x) do{if(!(x)){static const char m[]="NESTED_EPOLL_CHECK " #x "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 205;}}while(0)
struct event {unsigned events,pad;U data;};
static int fds[4]={-1,-1,-1,-1};
static long ctl(int q,int op,int fd,unsigned bits,U token){struct event e={bits,0,token};return S(21,q,op,fd,&e,0,0);}
static int ready(int q,int expected,U token){struct event e={0};long n=S(22,q,&e,1,expected?500:0,0,0);CHECK(n==expected);if(expected)CHECK((e.events&1)&&e.data==token);return 0;}
static int probe(void){
 for(int i=0;i<3;i++){fds[i]=(int)S(20,0x80000,0,0,0,0,0);CHECK(fds[i]>=0);}
 fds[3]=(int)S(19,0,0x80800,0,0,0,0);CHECK(fds[3]>=0);
 CHECK(ctl(fds[0],1,fds[3],1,11)==0&&ctl(fds[1],1,fds[0],1,22)==0&&ctl(fds[2],1,fds[1],1,33)==0);
 CHECK(ctl(fds[0],1,fds[0],1,44)==-22);CHECK(ctl(fds[0],1,fds[2],1,44)==-40);
 CHECK(ready(fds[2],0,0)==0);U value=1;CHECK(S(64,fds[3],&value,8,0,0,0)==8);
 CHECK(ready(fds[2],1,33)==0&&ready(fds[2],1,33)==0&&ready(fds[1],1,22)==0&&ready(fds[0],1,11)==0);
 CHECK(S(63,fds[3],&value,8,0,0,0)==8&&value==1);
 CHECK(ready(fds[0],0,0)==0&&ready(fds[1],0,0)==0&&ready(fds[2],0,0)==0);
 CHECK(ctl(fds[1],3,fds[0],0x40000001U,22)==0);value=1;CHECK(S(64,fds[3],&value,8,0,0,0)==8);
 CHECK(ready(fds[2],1,33)==0&&ready(fds[1],1,22)==0&&ready(fds[2],0,0)==0);
 CHECK(ctl(fds[1],3,fds[0],0x40000001U,22)==0&&ready(fds[2],1,33)==0&&ready(fds[1],1,22)==0);
 CHECK(S(63,fds[3],&value,8,0,0,0)==8&&ready(fds[0],0,0)==0);
 CHECK(S(57,fds[0],0,0,0,0,0)==0);fds[0]=-1;
 CHECK(ready(fds[1],0,0)==0&&ready(fds[2],0,0)==0);return 0;
}
void _start(void){int r=probe();for(int i=0;i<4;i++)if(fds[i]>=0)S(57,fds[i],0,0,0,0,0);if(!r){static const char m[]="LINUX_NESTED_EPOLL_LIFETIME_PASS\n";S(64,1,m,sizeof(m)-1,0,0,0);}S(94,r,0,0,0,0,0);for(;;){}}
