/* Original Arch Bash on a PTY allocated entirely through Linux system calls.
 * Diagnostic parent drives commands; it is not a replacement Linux shell. */
typedef unsigned long u64;
static long sc(u64 n,u64 a,u64 b,u64 c,u64 d,u64 e,u64 f){
 register u64 x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c;
 register u64 x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;
}
#define SC(n,a,b,c,d) sc(n,(u64)(a),(u64)(b),(u64)(c),(u64)(d),0,0)
#define CHECK(e) do{if(!(e)){static const char m[]="TTY_SESSION_CHECK " #e "\n";SC(64,2,m,sizeof(m)-1,0);return 201;}}while(0)
#ifndef RD_TTY_INTERACTIVE
static int contains(const char *s,const char *needle){for(;*s;s++){unsigned i=0;while(needle[i]&&s[i]==needle[i])i++;if(!needle[i])return 1;}return 0;}
#ifdef RD_TTY_JOB_CONTROL
static unsigned occurrences(const char *s,const char *needle){unsigned count=0;for(;*s;s++){unsigned i=0;while(needle[i]&&s[i]==needle[i])i++;if(!needle[i])count++;}return count;}
#endif
#endif
static void __attribute__((unused)) number(long value){char b[32];unsigned n=0;u64 v=value<0?-value:value;do{b[n++]='0'+v%10;v/=10;}while(v);if(value<0)SC(64,2,"-",1,0);while(n)SC(64,2,&b[--n],1,0);SC(64,2,"\n",1,0);}
#ifndef RD_TTY_INTERACTIVE
static char output[32768];
#endif
#ifdef RD_TTY_JOB_CONTROL
static int job_control(long master,long child)
{
 unsigned used=0,start=0;int phase=0,status=0;long got=0;
 for(unsigned tries=0;tries<200;tries++){
  struct {int fd;short events,revents;} poll={(int)master,1,0};struct {long sec,nsec;} timeout={0,100000000};
  long ready=sc(73,(u64)&poll,1,(u64)&timeout,0,8,0);CHECK(ready>=0||ready==-4);
  if(ready>0){long n=SC(63,master,output+used,sizeof(output)-used-1,0);
   if(n>0){SC(64,1,output+used,n,0);used+=n;output[used]=0;CHECK(used<sizeof(output)-1);}else CHECK(n==0||n==-4||n==-5||n==-11);}
  int foreground=0;CHECK(SC(29,master,0x540f,&foreground,0)==0);
  if(phase==0&&contains(output,"rdxnu-arch# ")){
   const char command[]="printf 'JOB_CAT_READY\\n'; /usr/bin/cat\n";
   CHECK(SC(64,master,command,sizeof(command)-1,0)==sizeof(command)-1);phase=1;start=used;
  }else if(phase==1&&contains(output+start,"JOB_CAT_READY\r\n")&&foreground!=child){
   CHECK(SC(64,master,"\032",1,0)==1);phase=2;start=used;
  }else if(phase==2&&contains(output+start,"Stopped")&&contains(output+start,"rdxnu-arch# ")){
   CHECK(SC(64,master,"fg\n",3,0)==3);phase=3;start=used;
  }else if(phase==3&&foreground!=child){
   CHECK(SC(64,master,"\003",1,0)==1);phase=4;start=used;
  }else if(phase==4&&contains(output+start,"rdxnu-arch# ")){
   const char background[]="/usr/bin/cat &\n";
   CHECK(SC(64,master,background,sizeof(background)-1,0)==sizeof(background)-1);phase=5;start=used;
  }else if(phase==5&&contains(output+start,"rdxnu-arch# ")){
   CHECK(SC(64,master,"jobs\n",5,0)==5);phase=6;start=used;
  }else if(phase==6&&contains(output+start,"rdxnu-arch# ")){
   if(contains(output+start,"Stopped")){CHECK(SC(64,master,"fg\n",3,0)==3);phase=7;}
   else CHECK(SC(64,master,"jobs\n",5,0)==5);
   start=used;
  }else if(phase==7&&foreground!=child){
   const char resumed[]="BG_CAT_RESUMED\n";
   CHECK(SC(64,master,resumed,sizeof(resumed)-1,0)==sizeof(resumed)-1);phase=8;start=used;
  }else if(phase==8&&occurrences(output+start,"BG_CAT_RESUMED\r\n")==2){
   /* One terminal echo plus cat's output proves the resumed read is live. */
   CHECK(SC(64,master,"\003",1,0)==1);phase=9;start=used;
  }else if(phase==9&&contains(output+start,"rdxnu-arch# ")){
   const char finish[]="false & wait $!; printf 'ARCH_BG_WAIT_STATUS=%s\\n' \"$?\"; printf 'ARCH_JOB_CONTROL_DONE\\n'; exit 37\n";
   CHECK(SC(64,master,finish,sizeof(finish)-1,0)==sizeof(finish)-1);phase=10;
  }
  got=SC(260,child,&status,1,0);CHECK(got==0||got==child);
  if(got==child){
   /* Reaping Bash does not consume its queued PTY output. Drain the
    * nonblocking master before asserting the final command markers. */
   for(;;){
    CHECK(used<sizeof(output)-1);
    long n=SC(63,master,output+used,sizeof(output)-used-1,0);
    if(n>0){SC(64,1,output+used,n,0);used+=n;output[used]=0;}
    else if(n==-4)continue;
    else {CHECK(n==0||n==-5||n==-11);break;}
   }
   break;
  }
 }
 if(phase!=10||got!=child||status!=(37<<8)){SC(64,2,"TTY_JOB_PHASE_STATUS\n",21,0);number(phase);number(status);}
 CHECK(phase==10&&got==child&&status==(37<<8)&&contains(output,"ARCH_BG_WAIT_STATUS=1\r\n")&&contains(output,"ARCH_JOB_CONTROL_DONE\r\n"));
 CHECK(SC(57,master,0,0,0)==0&&SC(39,"/dev/pts",0,0,0)==0&&SC(39,"/proc",0,0,0)==0&&SC(39,"/dev",0,0,0)==0);
 const char pass[]="ARCH_TTY_JOB_CONTROL_CORE_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);return 0;
}
#endif
int session_main(void){
 struct {long sec,usec;} wall={};struct {long sec,nsec;} clock={};unsigned ids[3]={1,1,1};char cwd[64]={};
 CHECK(SC(17,cwd,sizeof(cwd),0,0)==2&&cwd[0]=='/'&&!cwd[1]);
 CHECK(SC(148,&ids[0],&ids[1],&ids[2],0)==0&&!ids[0]&&!ids[1]&&!ids[2]);
 CHECK(SC(150,&ids[0],&ids[1],&ids[2],0)==0&&!ids[0]&&!ids[1]&&!ids[2]);
 CHECK(SC(169,&wall,0,0,0)==0&&wall.sec>1700000000&&wall.usec>=0&&wall.usec<1000000);
 CHECK(SC(113,0,&clock,0,0)==0&&clock.sec>=wall.sec&&clock.sec-wall.sec<3);
 CHECK(SC(169,(void *)1,0,0,0)==-14&&SC(148,(void *)1,&ids[1],&ids[2],0)==-14);
 const char abi[]="ARCH_TTY_ABI_CORE_PASS\r\n";CHECK(SC(64,1,abi,sizeof(abi)-1,0)==sizeof(abi)-1);
 CHECK(sc(40,(u64)"devtmpfs",(u64)"/dev",(u64)"devtmpfs",10,(u64)"mode=0755,size=4m",0)==0);
 CHECK(sc(40,(u64)"devpts",(u64)"/dev/pts",(u64)"devpts",10,(u64)"newinstance,gid=5,mode=0620,ptmxmode=0666",0)==0);
 CHECK(sc(40,(u64)"proc",(u64)"/proc",(u64)"proc",14,0,0)==0);
 long master=SC(56,-100,"/dev/ptmx",0x902,0);CHECK(master>=0);int index=-1;
 CHECK(SC(29,master,0x80045430,&index,0)==0&&index==0);int locked=0;CHECK(SC(29,master,0x40045431,&locked,0)==0);
 long slave=SC(56,-100,"/dev/pts/0",0x102,0);CHECK(slave>=0);
 unsigned short size[4]={32,100,0,0};
#ifdef RD_TTY_INTERACTIVE
 CHECK(SC(63,3,size,sizeof(size),0)==sizeof(size)&&SC(57,3,0,0,0)==0);
#endif
 CHECK(SC(29,slave,0x5414,size,0)==0);
 int parent_tid=-1,child_tid=-1;
 long child=sc(220,0x1300011,0,(u64)&parent_tid,0,(u64)&child_tid,0);CHECK(child>=0);
 if(child)CHECK(parent_tid==child&&child_tid==-1);
 if(!child){CHECK(child_tid==SC(178,0,0,0,0)&&parent_tid==-1);
  CHECK(SC(129,SC(172,0,0,0,0),19,0,0)==0);CHECK(SC(57,master,0,0,0)==0&&SC(157,0,0,0,0)>0&&SC(29,slave,0x540e,0,0)==0);
  for(int i=0;i<3;i++)CHECK(SC(24,slave,i,0,0)==i);if(slave>2)CHECK(SC(57,slave,0,0,0)==0);
  const char *args[]={"/usr/bin/bash","--noprofile","--norc","-i",0};
  const char *env[]={"PATH=/usr/bin","HOME=/root","TERM=vt100","LANG=C","PS1=rdxnu-arch# ","HISTFILE=/dev/null",0};
  long result=SC(221,args[0],args,env,0);SC(64,2,"BASH_EXEC_ERROR=",16,0);number(result);return 202;
 }
 int transition=0;
 CHECK(SC(260,child,&transition,2,0)==child&&transition==((19<<8)|0x7f));
 CHECK(SC(129,child,18,0,0)==0&&SC(260,child,&transition,8,0)==child&&transition==0xffff);
 const char waiting[]="ARCH_TTY_WAIT_STATES_PASS\r\n";CHECK(SC(64,1,waiting,sizeof(waiting)-1,0)==sizeof(waiting)-1);
 CHECK(SC(57,slave,0,0,0)==0);
#ifdef RD_TTY_JOB_CONTROL
 return job_control(master,child);
#elif defined(RD_TTY_INTERACTIVE)
 /* Disable stdin with fd=-1 while buffered input awaits the PTY. This
  * avoids repeatedly polling a readable pipe that we cannot consume yet. */
 int status=0;char pending[4096],bytes[4096];unsigned count=0,offset=0;
 for(;;){
  struct {int fd;short events,revents;} poll[2]={{(int)master,(short)(1|(count>offset?4:0)),0},{count==offset?0:-1,1,0}};
  struct {long sec,nsec;} timeout={0,100000000};long ready=sc(73,(u64)poll,2,(u64)&timeout,0,8,0);if(ready<0&&ready!=-4){SC(64,2,"TTY_RELAY_POLL_ERROR=",21,0);number(ready);}CHECK(ready>=0||ready==-4);
  if(poll[1].revents&1){long n=SC(63,0,pending,sizeof(pending),0);if(n>0){count=(unsigned)n;offset=0;}else if(!n)break;else CHECK(n==-4||n==-11);}
  if((poll[0].revents&4)&&count>offset){long n=SC(64,master,pending+offset,count-offset,0);if(n>0)offset+=(unsigned)n;else CHECK(n==-4||n==-11);}
  if(poll[0].revents&1){long n=SC(63,master,bytes,sizeof(bytes),0);if(n>0){long at=0;while(at<n){long put=SC(64,1,bytes+at,n-at,0);CHECK(put>0||put==-4);if(put>0)at+=put;}}else CHECK(n==0||n==-4||n==-11||n==-5);}
  long got=SC(260,child,&status,1,0);CHECK(got==0||got==child);if(got==child)break;
  if(poll[1].revents&16)break;
 }
 (void)SC(129,child,15,0,0);(void)SC(260,child,&status,0,0);
 CHECK(SC(57,master,0,0,0)==0&&SC(39,"/dev/pts",0,0,0)==0&&SC(39,"/proc",0,0,0)==0&&SC(39,"/dev",0,0,0)==0);
 return 0;
#else
 const char command[]="printf '\\nARCH_TTY_READY\\n'; test -t 0 && test -t 1 && printf 'ARCH_TTY_ATTACHED\\n'; printf 'native-pty\\n' | /usr/bin/cat; /usr/bin/pwd; printf 'ARCH_TTY_COMMANDS_DONE\\n'; exit 37\n";
 int sent=0;
 unsigned used=0;int status=0;long got=0;
 for(unsigned tries=0;tries<200;tries++){
  struct {int fd;short events,revents;} poll={master,1,0};struct {long sec,nsec;} timeout={0,100000000};
  long ready=sc(73,(u64)&poll,1,(u64)&timeout,0,8,0);CHECK(ready>=0||ready==-4);
  if(ready>0){long n=SC(63,master,output+used,sizeof(output)-used-1,0);
   if(n>0){SC(64,1,output+used,n,0);used+=n;output[used]=0;CHECK(used<sizeof(output)-1);}else if(n!=-11&&n!=-4&&n!=-5)CHECK(n==0);}
  if(!sent&&contains(output,"rdxnu-arch# ")){CHECK(SC(64,master,command,sizeof(command)-1,0)==sizeof(command)-1);sent=1;}
  got=SC(260,child,&status,1,0);CHECK(got==0||got==child);if(got==child)break;
 }
 SC(64,2,"ARCH_TTY_SHELL_STATUS=",22,0);number(status);
 CHECK(got==child&&status==(37<<8));
 CHECK(contains(output,"ARCH_TTY_READY\r\n")&&contains(output,"ARCH_TTY_ATTACHED\r\n")&&contains(output,"native-pty\r\n")&&contains(output,"ARCH_TTY_COMMANDS_DONE\r\n"));
 CHECK(SC(57,master,0,0,0)==0&&SC(39,"/dev/pts",0,0,0)==0&&SC(39,"/proc",0,0,0)==0&&SC(39,"/dev",0,0,0)==0);
 const char pass[]="ARCH_PTY_SHELL_CORE_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);return 0;
#endif
}
__asm__(".text\n.global _start\n_start:\nbl session_main\nmov x8,#94\nsvc #0\nb .\n");
