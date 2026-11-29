/* Shared AArch64 fixture for proc UUIDs and pollable UTS identity. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f){
 register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;
}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char text[]="PROC_IDENTITY_CHECK " #e "\n";S(64,2,text,sizeof(text)-1,0,0,0);return 204;}}while(0)
static int equal(const char *a,const char *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return 0;return 1;}
static const char hostname_path[] = "/proc/sys/kernel/hostname";
static struct { char system[65], node[65], release[65], version[65], machine[65], domain[65]; } uts;

static int check_capability_status(void)
{
 struct {unsigned version;int pid;} header={0x20080522,0};
 struct {unsigned effective,permitted,inheritable;} caps[2]={};
 CHECK(S(90,&header,caps,0,0,0,0)==0);
 U bounding=0;
 for(unsigned bit=0;bit<=40;bit++){
  long present=S(167,23,bit,0,0,0,0);
  CHECK(present==0||present==1);
  bounding|=(U)present<<bit;
 }
 const struct {const char *label;U value;} expected[]={
  {"CapInh:",((U)caps[1].inheritable<<32)|caps[0].inheritable},
  {"CapPrm:",((U)caps[1].permitted<<32)|caps[0].permitted},
  {"CapEff:",((U)caps[1].effective<<32)|caps[0].effective},
  {"CapBnd:",bounding},{"CapAmb:",0},
 };
 char text[4096];
 long fd=S(56,-100,"/proc/self/status",0,0,0,0);
 CHECK(fd>=0);
 long length=S(63,fd,text,sizeof(text),0,0,0);
 CHECK(length>0&&length<(long)sizeof(text)&&S(57,fd,0,0,0,0,0)==0);
 unsigned found=0;
 for(long start=0;start<length;){
  long end=start;while(end<length&&text[end]!='\n')end++;
  if(end-start==24&&text[start+7]=='\t'){
   for(unsigned i=0;i<sizeof(expected)/sizeof(expected[0]);i++){
    if(!equal(text+start,expected[i].label,7))continue;
    U value=0;
    for(long at=start+8;at<end;at++){
     unsigned digit=(unsigned)(text[at]-'0');
     if(digit>9)digit=(unsigned)(text[at]-'a'+10);
     CHECK(digit<16);
     value=value*16+digit;
    }
    CHECK(value==expected[i].value);
    found|=1U<<i;
   }
  }
  start=end+1;
 }
 CHECK(found==31);
 return 0;
}

static int check_hostname(long fd)
{
 char value[66];
 CHECK(S(160,&uts,0,0,0,0,0)==0);
 unsigned length=0;
 while(length<sizeof(uts.node)&&uts.node[length])length++;
 CHECK(length<sizeof(uts.node));
 CHECK(S(62,fd,0,0,0,0,0)==0);
 CHECK(S(63,fd,value,sizeof(value),0,0,0)==length+1);
 CHECK(equal(value,uts.node,length)&&value[length]=='\n');
 return 0;
}

static int inspect_hostname(void)
{
 static const char name[]="rdxnu-hostname-probe";
 long fd=S(56,-100,hostname_path,0x80900,0,0,0);
 long pollfd=S(56,-100,hostname_path,0,0,0,0);
 long ep=S(20,0x80000,0,0,0,0,0);
 struct { unsigned events,padding; U data; } event={0,0,0x314159};
 struct { int fd; short events,revents; } poll={(int)pollfd,2,0};
 struct { long sec,nsec; } timeout={0,0};
 CHECK(fd>=0&&pollfd>=0&&ep>=0&&check_hostname(fd)==0);
 CHECK(S(21,ep,1,fd,&event,0,0)==0);
 CHECK(S(22,ep,&event,1,0,0,0)==0);
 CHECK(S(73,&poll,1,&timeout,0,0,0)==0);
 CHECK(S(161,1,1,0,0,0,0)==-14&&S(161,name,65,0,0,0,0)==-22);
 CHECK(S(161,name,sizeof(name)-1,0,0,0,0)==0);
 CHECK(S(22,ep,&event,1,500,0,0)==1&&event.events==8&&event.data==0x314159);
 CHECK(S(22,ep,&event,1,0,0,0)==0);
 CHECK(S(73,&poll,1,&timeout,0,0,0)==1&&poll.revents==10);
 CHECK(S(73,&poll,1,&timeout,0,0,0)==0);
 CHECK(check_hostname(fd)==0&&equal(name,uts.node,sizeof(name)));
 CHECK(S(57,fd,0,0,0,0,0)==0&&S(57,pollfd,0,0,0,0,0)==0&&S(57,ep,0,0,0,0,0)==0);
 return 0;
}
static int valid(const char *s){
 for(unsigned i=0;i<36;i++){
  if(i==8||i==13||i==18||i==23){if(s[i]!='-')return 0;}
  else if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;
 }
 return s[36]=='\n';
}
static int read_id(const char *path,char out[37]){
 long fd=S(56,-100,path,0,0,0,0);
 if(fd<0){unsigned length=0;while(path[length])length++;S(64,2,path,length,0,0,0);char code[]=" open=0x0000000000000000\n";for(unsigned i=0;i<16;i++)code[8+i]="0123456789abcdef"[((U)fd>>(60-4*i))&15];S(64,2,code,sizeof(code)-1,0,0,0);}
 CHECK(fd>=0);
 CHECK(S(63,fd,(void *)1,37,0,0,0)==-14);
 CHECK(S(63,fd,out,37,0,0,0)==37&&valid(out));
 CHECK(S(63,fd,out,37,0,0,0)==0&&S(57,fd,0,0,0,0,0)==0);return 0;
}
static int inspect(const char expected[37]){
 const char *boot="/proc/sys/kernel/random/boot_id",*random="/proc/sys/kernel/random/uuid";
 char value[37],partial[37],prior[37];CHECK(read_id(boot,value)==0&&equal(value,expected,37));
 CHECK(S(56,-100,boot,1,0,0,0)==-13&&S(56,-100,random,1,0,0,0)==-13);
 CHECK(read_id("/proc/sys/kernel/random/../random/boot_id",value)==0&&equal(value,expected,37));
 long fd=S(56,-100,boot,0,0,0,0);CHECK(fd>=0&&"partial boot open");
 CHECK(S(63,fd,partial,7,0,0,0)==7&&S(63,fd,partial+7,30,0,0,0)==30&&equal(partial,expected,37));
 CHECK(S(62,fd,36,0,0,0,0)==36&&S(63,fd,value,37,0,0,0)==1&&value[0]=='\n');
 CHECK(S(62,fd,0,0,0,0,0)==0&&S(63,fd,value,37,0,0,0)==37&&equal(value,expected,37)&&S(57,fd,0,0,0,0,0)==0);
 CHECK(read_id(random,prior)==0);
 for(unsigned i=0;i<16;i++){
  CHECK(read_id(random,value)==0&&!equal(value,prior,37));
  CHECK(value[14]=='4'&&(value[19]=='8'||value[19]=='9'||value[19]=='a'||value[19]=='b'));
  for(unsigned j=0;j<37;j++)prior[j]=value[j];
 }
 fd=S(56,-100,"/proc/sys/kernel/random",0x4000,0,0,0);CHECK(fd>=0);
 char entries[512];long bytes=S(61,fd,entries,sizeof(entries),0,0,0);CHECK(bytes>0);
 unsigned found=0;
 for(long at=0;at<bytes;){
  unsigned short length=*(unsigned short *)(entries+at+16);CHECK(length>=20&&at+length<=bytes);
  char *name=entries+at+19;
  if(equal(name,"boot_id",8)){CHECK(entries[at+18]==8);found|=1;}
  if(equal(name,"uuid",5)){CHECK(entries[at+18]==8);found|=2;}
  at+=length;
 }
 CHECK(found==3&&S(57,fd,0,0,0,0,0)==0);return 0;
}
static const char uts_path[]="/proc/self/ns/uts";
static const char uts_domain_path[]="/proc/sys/kernel/domainname";
static const char base_domain[]="rdxnu-test-domain";
static const char private_node[]="rdxnu-private-host";
static const char private_domain[]="rdxnu-private-domain";
static const char grandchild_node[]="rdxnu-inherited-host";
static const U newuts=0x04000000;
static U namespace_ino(long fd)
{
 union { U words[32]; char buffer[256]; } result;
 if(S(291,fd,"",0x1000,0x100,result.buffer,0))return 0;
 return result.words[4];
}
static int child_passed(long pid)
{
 int status=-1;
 return S(260,pid,&status,0,0,0,0)==pid&&status==0;
}
static void exit_probe(int result)
{
 S(94,result,0,0,0,0,0);
 for(;;){}
}
static int expect_uts(const char *node,const char *domain,unsigned domain_size)
{
 CHECK(S(160,&uts,0,0,0,0,0)==0);
 unsigned length=0;
 while(node[length])length++;
 CHECK(equal(uts.node,node,length+1)&&equal(uts.domain,domain,domain_size));
 long host=S(56,-100,hostname_path,0,0,0,0);
 CHECK(host>=0&&check_hostname(host)==0&&S(57,host,0,0,0,0,0)==0);
 long fd=S(56,-100,uts_domain_path,0,0,0,0);
 char value[66];
 CHECK(fd>=0&&S(63,fd,value,sizeof(value),0,0,0)==domain_size);
 CHECK(equal(value,domain,domain_size-1)&&value[domain_size-1]=='\n');
 CHECK(S(57,fd,0,0,0,0,0)==0);
 return 0;
}
static int child_uts(long basefd,U base_ino,const char *base_node,int via_clone)
{
 CHECK(expect_uts(base_node,base_domain,sizeof(base_domain))==0);
 if(!via_clone)CHECK(S(97,newuts,0,0,0,0,0)==0);
 long privatefd=S(56,-100,uts_path,0x80000,0,0,0);
 CHECK(privatefd>=0);
 U private_ino=namespace_ino(privatefd);
 CHECK(private_ino&&private_ino!=base_ino&&namespace_ino(basefd)==base_ino);
 CHECK(S(161,private_node,sizeof(private_node)-1,0,0,0,0)==0);
 CHECK(S(162,private_domain,sizeof(private_domain)-1,0,0,0,0)==0);
 CHECK(expect_uts(private_node,private_domain,sizeof(private_domain))==0);
 long child=S(220,17,0,0,0,0,0);
 CHECK(child>=0);
 if(!child){
  long fd=S(56,-100,uts_path,0x80000,0,0,0);
  int same=fd>=0&&namespace_ino(fd)==private_ino;
  exit_probe(same&&S(161,grandchild_node,sizeof(grandchild_node)-1,0,0,0,0)==0?0:1);
 }
 CHECK(child_passed(child));
 CHECK(expect_uts(grandchild_node,private_domain,sizeof(private_domain))==0);
 CHECK(S(268,basefd,0,0,0,0,0)==0&&expect_uts(base_node,base_domain,sizeof(base_domain))==0);
 /* Only the open FD pins the old namespace here. Join it again by handle. */
 CHECK(S(268,privatefd,newuts,0,0,0,0)==0);
 CHECK(expect_uts(grandchild_node,private_domain,sizeof(private_domain))==0);
 CHECK(S(57,privatefd,0,0,0,0,0)==0);
 return 0;
}
static int inspect_uts_namespaces(void)
{
 CHECK(S(160,&uts,0,0,0,0,0)==0);
 char base_node[65];for(unsigned i=0;i<sizeof(base_node);i++)base_node[i]=uts.node[i];
 CHECK(S(162,base_domain,sizeof(base_domain)-1,0,0,0,0)==0);
 long basefd=S(56,-100,uts_path,0x80000,0,0,0);
 CHECK(basefd>=0);
 U base_ino=namespace_ino(basefd);
 CHECK(base_ino&&S(268,basefd,0x20000000,0,0,0,0)==-22);
 int pipe[2];
 CHECK(S(59,pipe,0,0,0,0,0)==0&&S(268,pipe[0],newuts,0,0,0,0)==-22);
 CHECK(S(57,pipe[0],0,0,0,0,0)==0&&S(57,pipe[1],0,0,0,0,0)==0);
 for(int via_clone=0;via_clone<=1;via_clone++){
  long child=S(220,(via_clone?newuts:0)|17,0,0,0,0,0);
  CHECK(child>=0);
  if(!child)exit_probe(child_uts(basefd,base_ino,base_node,via_clone));
  CHECK(child_passed(child)&&expect_uts(base_node,base_domain,sizeof(base_domain))==0);
 }
 CHECK(S(57,basefd,0,0,0,0,0)==0);
 return 0;
}
static int probe(void){
 CHECK(S(53,-100,"/",0755,0,0,0)==0);
 CHECK(S(40,"proc","/proc","proc",0,0,0)==0);
 CHECK(check_capability_status()==0);
 CHECK(inspect_hostname()==0);
 CHECK(inspect_uts_namespaces()==0);
 char boot[37],again[37];CHECK(read_id("/proc/sys/kernel/random/boot_id",boot)==0&&inspect(boot)==0);
 CHECK(S(64,1,"PROC_BOOT_ID=",13,0,0,0)==13&&S(64,1,boot,37,0,0,0)==37);
 CHECK(S(39,"/proc",0,0,0,0,0)==0&&S(40,"proc","/proc","proc",0,0,0)==0);
 CHECK(read_id("/proc/sys/kernel/random/boot_id",again)==0&&equal(boot,again,37));
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){
  CHECK(S(167,24,0,0,0,0,0)==0&&S(167,23,0,0,0,0,0)==0);
  CHECK(check_capability_status()==0);
  CHECK(S(159,0,0,0,0,0,0)==0&&S(144,65534,0,0,0,0,0)==0&&S(146,65534,0,0,0,0,0)==0);
  CHECK(check_capability_status()==0);
  long fd=S(56,-100,hostname_path,0,0,0,0);
  CHECK(fd>=0&&check_hostname(fd)==0&&S(57,fd,0,0,0,0,0)==0);
  CHECK(S(161,"blocked",7,0,0,0,0)==-1);
  CHECK(S(97,newuts,0,0,0,0,0)==-1&&S(220,newuts|17,0,0,0,0,0)==-1);
  fd=S(56,-100,uts_path,0,0,0,0);
  CHECK(fd>=0&&S(268,fd,newuts,0,0,0,0)==-1&&S(57,fd,0,0,0,0,0)==0);
  int result=inspect(boot);S(94,result,0,0,0,0,0);for(;;){}
 }
 int status=-1;CHECK(S(260,child,&status,0,0,0,0)==child&&status==0);
 CHECK(S(39,"/proc",0,0,0,0,0)==0);return 0;
}
void _start(void){int result=probe();if(!result){static const char pass[]="LINUX_PROC_BOOT_RANDOM_IDENTITY_PASS\nLINUX_PROC_HOSTNAME_PASS\nLINUX_PROC_CAPABILITY_STATUS_PASS\nLINUX_UTS_NAMESPACE_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);}exit_probe(result);}
