/* Shared raw Linux/XNU mount publication and held-mountinfo notification test. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f){register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;__asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(x) do{if(!(x)){static const char text[]="MOUNT_NOTIFY_CHECK " #x "\n";S(64,2,text,sizeof(text)-1,0,0,0);return 205;}}while(0)
static int held=-1,ep=-1,independent=-1,duplicate=-1;static char text[32768];
static int contains(const char *needle){for(unsigned i=0;text[i];i++){unsigned j=0;while(needle[j]&&text[i+j]==needle[j])j++;if(!needle[j])return 1;}return 0;}
static int visible(void){CHECK(S(62,held,0,0,0,0,0)==0);long n=S(63,held,text,sizeof(text)-1,0,0,0);CHECK(n>=0);text[n]=0;return contains(" /tmp/childmnt ");}
#ifndef RD_MOUNT_VISIBILITY_ONLY
struct pollfd {int fd;short events,revents;};struct timespec {long sec,nsec;};
struct event {unsigned events,pad;U data;};
static void trace_value(long value){char buf[]="MOUNT_READINESS_RESULT=0x0000000000000000\n";for(unsigned i=0;i<16;i++)buf[sizeof("MOUNT_READINESS_RESULT=0x")-1+i]="0123456789abcdef"[((U)value>>(60-4*i))&15];S(64,2,buf,sizeof(buf)-1,0,0,0);}
static int poll_changed(int fd,int expected){
 struct pollfd p={fd,2,0};struct timespec timeout={0,expected?500000000:0};long n=S(73,&p,1,&timeout,0,0,0);if(n!=expected)trace_value(n);CHECK(n==expected);if(expected)CHECK((p.revents&10)==10);return 0;
}
static int changed(int expected){
#ifdef RD_MOUNT_EPOLL
 struct event event={0};long n=S(22,ep,&event,1,expected?500:0,0,0);if(n!=expected)trace_value(n);CHECK(n==expected);if(expected)CHECK((event.events&10)==10&&event.data==0x314159);return 0;
#else
 return poll_changed(held,expected);
#endif
}

#endif
static long make_mount(void)
{
#ifdef RD_MOUNT_NEWAPI
 long context=S(430,"tmpfs",1,0,0,0,0);if(context<0)return context;
 long result=S(431,context,1,"mode","1777",0,0);
 if(!result)result=S(431,context,1,"size","8m",0,0);
 if(!result)result=S(431,context,1,"nr_inodes","1024",0,0);
 if(!result)result=S(431,context,6,0,0,0,0);
 long mountfd=result?result:S(432,context,1,2|4,0,0,0);
 if(mountfd>=0){result=S(429,mountfd,"",-100,"/tmp/childmnt",4,0);S(57,mountfd,0,0,0,0,0);}else result=mountfd;
 S(57,context,0,0,0,0,0);return result;
#else
 return S(40,"tmpfs","/tmp/childmnt","tmpfs",2|4,"mode=1777,size=8m,nr_inodes=1024",0);
#endif
}
static int probe(void)
{
 CHECK(S(34,-100,"/tmp",0755,0,0,0)==0&&S(34,-100,"/tmp/childmnt",0755,0,0,0)==0);
 CHECK(S(40,"proc","/proc","proc",0,0,0)==0);held=(int)S(56,-100,"/proc/self/mountinfo",0x80000,0,0,0);CHECK(held>=0&&visible()==0);
#ifndef RD_MOUNT_VISIBILITY_ONLY
#ifdef RD_MOUNT_EPOLL
 if(ep<0){ep=(int)S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);struct event event={2,0,0x314159};long n=S(21,ep,1,held,&event,0,0);if(n)trace_value(n);CHECK(n==0);}
#endif
 independent=(int)S(56,-100,"/proc/self/mountinfo",0x80000,0,0,0);CHECK(independent>=0);
 CHECK(changed(0)==0&&poll_changed(independent,0)==0);
 CHECK(S(39,"/tmp/childmnt",0,0,0,0,0)<0);
 CHECK(changed(0)==0&&poll_changed(independent,0)==0);
#endif
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){long r=make_mount();S(94,r?206:0,0,0,0,0,0);for(;;){}}
 int status=-1;CHECK(S(260,child,&status,0,0,0,0)==child&&status==0);
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(changed(1)==0&&changed(0)==0);
 CHECK(poll_changed(independent,1)==0&&poll_changed(independent,0)==0);
#endif
 /* Dup shares the open description; retain the registered fd while reading. */
 duplicate=(int)S(25,held,1030,0,0,0,0);CHECK(duplicate>=0);
 int original=held;held=(int)duplicate;CHECK(visible()==1);held=original;
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(changed(0)==0);
#endif
 CHECK(S(40,0,"/tmp/childmnt",0,32|1|2|4,0,0)==0);
 /* Multiple real changes coalesce into one pending observation. */
 CHECK(S(40,0,"/tmp/childmnt",0,32|2|4,0,0)==0);
 CHECK(S(40,0,"/tmp/childmnt",0,32|1|2|4,0,0)==0);
 /* Reading the new snapshot must not acknowledge the poll generation. */
 CHECK(visible()==1&&contains(" /tmp/childmnt ro"));
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(changed(1)==0&&changed(0)==0);
 CHECK(poll_changed(independent,1)==0&&poll_changed(independent,0)==0);
#endif
 CHECK(S(56,-100,"/tmp/childmnt/must-not-exist",0x41,0600,0,0)==-30);
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(poll_changed(duplicate,0)==0);
#endif
 CHECK(S(57,duplicate,0,0,0,0,0)==0);duplicate=-1;
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(changed(0)==0);
#endif
 CHECK(S(39,"/tmp/childmnt",0,0,0,0,0)==0);
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(changed(1)==0&&changed(0)==0);
 CHECK(poll_changed(independent,1)==0&&poll_changed(independent,0)==0);
#endif
 CHECK(visible()==0);
#ifndef RD_MOUNT_VISIBILITY_ONLY
 CHECK(changed(0)==0);
#endif
 return 0;
}
void _start(void){int result=probe();if(ep>=0)S(57,ep,0,0,0,0,0);if(held>=0)S(57,held,0,0,0,0,0);if(independent>=0)S(57,independent,0,0,0,0,0);if(duplicate>=0)S(57,duplicate,0,0,0,0,0);S(39,"/tmp/childmnt",0,0,0,0,0);S(39,"/proc",0,0,0,0,0);S(35,-100,"/tmp/childmnt",0x200,0,0,0);S(35,-100,"/tmp",0x200,0,0,0);
 if(!result){
#ifdef RD_MOUNT_VISIBILITY_ONLY
 static const char pass[]="LINUX_CHILD_MOUNT_VISIBILITY_PASS\n";
#else
 static const char pass[]="LINUX_CHILD_MOUNT_VISIBILITY_NOTIFY_PASS\n";
#endif
 S(64,1,pass,sizeof(pass)-1,0,0,0);}S(94,result,0,0,0,0,0);for(;;){}}
