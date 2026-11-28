/* Linux capability wire negotiation and the empty ambient set. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="AMBIENT_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
struct cap_header {unsigned version;int pid;};
struct cap_word {unsigned effective,permitted,inheritable;};
static int capability_abi(long uid,long euid)
{
 const unsigned v1=0x19980330,v2=0x20071026,v3=0x20080522;
 struct cap_header header={0,0};
 struct cap_word words[2]={{0},{0}};
 CHECK(S(90,&header,0,0,0,0,0)==0&&header.version==v3);
 header.version=0;
 CHECK(S(90,&header,words,0,0,0,0)==-22&&header.version==v3);
 header.version=0;
 CHECK(S(91,&header,words,0,0,0,0)==-22&&header.version==v3);
 CHECK(S(90,1,words,0,0,0,0)==-14&&S(91,1,words,0,0,0,0)==-14);
 header.pid=-1;
 CHECK(S(90,&header,words,0,0,0,0)==-22&&S(91,&header,words,0,0,0,0)==-1);
 header.pid=0x7fffffff;
 CHECK(S(90,&header,words,0,0,0,0)==-3);
 header.pid=(int)S(172,0,0,0,0,0,0);
 if(uid&&euid){
  header.version=v1;
  words[0]=(struct cap_word){1,1,1};words[1]=(struct cap_word){7,7,7};
  CHECK(S(90,&header,words,0,0,0,0)==0&&!words[0].effective&&!words[0].permitted&&!words[0].inheritable);
  CHECK(words[1].effective==7&&words[1].permitted==7&&words[1].inheritable==7);
  header.version=v2;
  CHECK(S(90,&header,words,0,0,0,0)==0&&!words[1].effective&&!words[1].permitted&&!words[1].inheritable);
  header.version=v3;
  CHECK(S(90,&header,1,0,0,0,0)==-14&&S(91,&header,1,0,0,0,0)==-14);
  CHECK(S(91,&header,words,0,0,0,0)==0);
  words[1].permitted=0x80000000;
  CHECK(S(91,&header,words,0,0,0,0)==0);
  words[0].effective=words[0].permitted=1;
  CHECK(S(91,&header,words,0,0,0,0)==-1);
  CHECK(S(90,&header,words,0,0,0,0)==0&&!words[0].effective&&!words[0].permitted);
 }
 if(!uid&&!euid){
  CHECK(S(90,&header,words,0,0,0,0)==0&&(words[0].effective&0xc1)==0xc1);
  long fd=S(56,-100,"/probe",0,0,0,0);CHECK(fd>=0);
  long child=S(220,17,0,0,0,0,0);
  CHECK(child>=0);
  if(!child){
   header.pid=0;
   CHECK(S(167,8,1,0,0,0,0)==0&&S(167,7,0,0,0,0,0)==1);
   words[0]=(struct cap_word){0xc0,0xc0,0};words[1]=(struct cap_word){0,0,0};
   CHECK(S(91,&header,words,0,0,0,0)==0);
   CHECK(S(175,0,0,0,0,0,0)==0&&S(55,fd,65534,-1,0,0,0)==-1);
#ifdef RD_AMBIENT_CONSTRAINTS
   CHECK(S(56,-100,"/probe",0,0,0,0)==-1&&S(220,17,0,0,0,0,0)==-1);
#endif
   CHECK(S(149,81,81,81,0,0,0)==0&&S(159,0,0,0,0,0,0)==0);
   CHECK(S(147,81,81,81,0,0,0)==0&&S(175,0,0,0,0,0,0)==81);
   CHECK(S(90,&header,words,0,0,0,0)==0&&!words[0].effective&&words[0].permitted==0xc0);
   CHECK(S(167,8,0,0,0,0,0)==0);
   words[0]=(struct cap_word){0,0,0};
   CHECK(S(91,&header,words,0,0,0,0)==0);
   CHECK(S(90,&header,words,0,0,0,0)==0&&!words[0].effective&&!words[0].permitted);
   CHECK(S(147,0,0,0,0,0,0)==-1);
   S(94,0,0,0,0,0,0);
   return 201;
  }
  int status=0;
  CHECK(S(260,child,&status,0,0,0,0)==child&&status==0);
  CHECK(S(90,&header,words,0,0,0,0)==0&&(words[0].effective&0xc1)==0xc1);
  CHECK(S(55,fd,65534,-1,0,0,0)==0&&S(57,fd,0,0,0,0,0)==0);
 }
 return 0;
}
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
 CHECK(S(167,24,41,0,0,0,0)==-22);
 static const char boundary[]="XNU_AMBIENT_BOUNDARIES_PASS\n";S(64,1,boundary,sizeof(boundary)-1,0,0,0);
#endif
 if(capability_abi(uid,euid))return 201;
 static const char pass[]="LINUX_EMPTY_AMBIENT_CORE_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
void _start(void){int result=probe();S(94,result,0,0,0,0,0);for(;;){}}
