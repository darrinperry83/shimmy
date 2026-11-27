typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f){register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="STACK_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
int probe(void){
 long mapped=S(222,0,65536,3,0x20022,-1,0);CHECK(mapped>0);
 volatile unsigned char *p=(void *)mapped;for(unsigned i=0;i<65536;i++)CHECK(p[i]==0);
 p[0]=37;p[65535]=91;
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){CHECK(p[0]==37&&p[65535]==91);p[0]=5;return 37;}
 int status;CHECK(S(260,child,&status,0,0,0,0)==child&&status==(37<<8));CHECK(p[0]==37);
 CHECK(S(226,mapped,65536,1,0,0,0)==0&&S(226,mapped,65536,3,0,0,0)==0);
 CHECK(S(215,mapped,65536,0,0,0,0)==0);
 CHECK(S(222,0,0,3,0x20022,-1,0)==-22);
 CHECK(S(222,0,65536,3,0x20022,-1,1)==-22);
#ifdef RD_STACK_MAP_CONSTRAINTS
 CHECK(S(222,0,65536,3,0x100,0,0)==-95);
 static const char boundary[]="XNU_STACK_MAP_BOUNDARIES_PASS\n";S(64,1,boundary,sizeof(boundary)-1,0,0,0);
#endif
 static const char pass[]="LINUX_STACK_MAP_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);return 0;
}
__asm__(".text\n.global _start\n_start:\nbl probe\nmov x8,#94\nsvc #0\nb .\n");
