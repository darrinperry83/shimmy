/* One unchanged ELF: real Linux reference and native XNU tmpfs driver. */
typedef unsigned long u64;
static long sc(u64 n,u64 a,u64 b,u64 c,u64 d,u64 e,u64 f){
 register u64 x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c;
 register u64 x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;
}
#define SC(n,a,b,c,d) sc(n,(u64)(a),(u64)(b),(u64)(c),(u64)(d),0,0)
#define CHECK(e) do{if(!(e)){static const char m[]="MOUNT_CHECK " #e "\n";SC(64,2,m,sizeof(m)-1,0);return stage;}}while(0)
static void progress(const char *p,unsigned n){SC(64,2,p,n,0);}
#define PROGRESS(s) progress(s "\n",sizeof(s))
static void number(const char *label,unsigned size,long value){char text[32];unsigned n=0;u64 x=value<0?(u64)-value:(u64)value;do{text[n++]='0'+x%10;x/=10;}while(x);SC(64,2,label,size,0);if(value<0)SC(64,2,"-",1,0);while(n)SC(64,2,&text[--n],1,0);SC(64,2,"\n",1,0);}
struct stamp{long sec;unsigned nsec;int pad;};
struct statx{unsigned mask,blksize;u64 attributes;unsigned nlink,uid,gid;unsigned short mode,pad;u64 ino,size,blocks,attributes_mask;struct stamp atime,btime,ctime,mtime;unsigned rmaj,rmin,dmaj,dmin;u64 mount;unsigned dio_mem,dio_off;u64 spare[12];};
struct statfs{long type,bsize;u64 blocks,bfree,bavail,files,ffree;int fsid[2];long namelen,frsize,flags,spare[4];};
struct sysinfo_data {long uptime;u64 loads[3],totalram,freeram,sharedram,bufferram,totalswap,freeswap;unsigned short procs,pad;unsigned alignment;u64 totalhigh,freehigh;unsigned mem_unit,reserved;};
_Static_assert(sizeof(struct sysinfo_data)==112,"Linux sysinfo layout");
_Static_assert(sizeof(struct statx)==256,"statx");
_Static_assert(sizeof(struct statfs)==120,"statfs");
static long statx(const char *path,struct statx *s){return sc(291,-100,(u64)path,0x4000,0x17ff,(u64)s,0);}
static long mount(const char *path,const char *opts,u64 flags){return sc(40,(u64)"tmpfs",(u64)path,(u64)"tmpfs",flags,(u64)opts,0);}
static long open(const char *p,int flags){return SC(56,-100,p,flags,0600);}
static long close(long fd){return SC(57,fd,0,0,0);}
static long unlink(const char *p){return SC(35,-100,p,0,0);}
static char data[16384];
static int equal(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static long read_file(const char *path,char *out,unsigned capacity){
 long fd=open(path,0);if(fd<0)return fd;unsigned used=0;long bytes;
 while(used<capacity-1){bytes=SC(63,fd,out+used,capacity-1-used,0);if(bytes<0){close(fd);return bytes;}if(!bytes)break;used+=bytes;}
 close(fd);out[used]=0;return used;
}
static long field_number(const char **text){long result=0;while(**text>='0'&&**text<='9')result=result*10+*(*text)++-'0';return result;}
static void fd_path(char *out,long fd){
 const char prefix[]="/proc/self/fd/";unsigned used=0;for(;prefix[used];used++)out[used]=prefix[used];
 char digits[24];unsigned count=0;do{digits[count++]='0'+fd%10;fd/=10;}while(fd);
 while(count)out[used++]=digits[--count];out[used]=0;
}
static int mount_record(const char *path,u64 id,u64 parent){
 if(read_file("/proc/self/mountinfo",data,sizeof(data))<=0)return 0;
 int matches=0;const char *line=data;
 while(*line){const char *p=line;u64 got=field_number(&p);if(*p++!=' ')return 0;u64 above=field_number(&p);
  for(int token=0;token<3;token++){while(*p&&*p!=' '&&*p!='\n')p++;if(*p++!=' ')return 0;}
  const char *name=p;while(*p&&*p!=' '&&*p!='\n')p++;
  unsigned length=p-name;unsigned i=0;while(i<length&&path[i]&&path[i]==name[i])i++;
  if(i==length&&!path[i]){if(got!=id||(parent&&above!=parent))return 0;matches++;}
  while(*p&&*p!='\n')p++;line=*p?p+1:p;
 }
 return matches==1;
}
static long tty_read_exact(long fd,char *bytes,unsigned wanted){
 unsigned used=0;
 while(used<wanted){struct {int fd;short events,revents;} poll={(int)fd,1,0};struct {long sec,nsec;} timeout={5,0};
  long ready=sc(73,(u64)&poll,1,(u64)&timeout,0,8,0);if(ready<0)return ready;if(!ready)return -110;
  long n=SC(63,fd,bytes+used,wanted-used,0);if(n==-4||n==-11)continue;if(n<=0)return n<0?n:(long)used;used+=(unsigned)n;
 }return (long)used;
}
struct lx_termios{unsigned in,out,control,local;unsigned char line,cc[19];};
static long tty_ioctl(long fd,unsigned command,void *arg){return SC(29,fd,command,arg,0);}
static void pts_path(char *out,unsigned index){const char prefix[]="/dev/pts/";unsigned used=0;for(;prefix[used];used++)out[used]=prefix[used];
 char digits[16];unsigned n=0;do{digits[n++]='0'+index%10;index/=10;}while(index);while(n)out[used++]=digits[--n];out[used]=0;}
static int pts_batch(void){
 int stage=199;struct statfs fs;struct statx st;char text[128]={};int index=-1,locked=-1;
 CHECK(sc(40,(u64)"devpts",(u64)"/dev/pts",(u64)"devpts",10,(u64)"newinstance,gid=5,mode=0620,ptmxmode=0666,max=2",0)==0);
 CHECK(SC(43,"/dev/pts",&fs,0,0)==0&&fs.type==0x1cd1);
 long master=open("/dev/ptmx",0x902);CHECK(master>=0&&tty_ioctl(master,0x80045430,&index)==0&&index==0);
 PROGRESS("TTY_PHASE_ALLOCATED");
 CHECK(tty_ioctl(master,0x80045439,&locked)==0&&locked==1);
 char path[64];pts_path(path,index);CHECK(statx(path,&st)==0&&(st.mode&0170000)==0020000&&(st.mode&07777)==0620&&st.gid==5&&st.rmaj==136&&st.rmin==0);
 CHECK(open(path,0x902)==-5);locked=0;CHECK(tty_ioctl(master,0x40045431,&locked)==0);
 long slave=open(path,0x102);CHECK(slave>=0);struct lx_termios t;
 CHECK(tty_ioctl(slave,0x5401,&t)==0);t.local|=2;t.local&=~8U;t.in|=256;t.cc[2]=127;t.cc[4]=4;
 CHECK(tty_ioctl(slave,0x5402,&t)==0);struct lx_termios got;CHECK(tty_ioctl(master,0x5401,&got)==0&&got.local==t.local&&got.control==t.control);
 struct {struct lx_termios base;unsigned in_speed,out_speed;} ext={};
 CHECK(tty_ioctl(slave,0x802c542a,&ext)==0&&ext.base.local==t.local&&ext.out_speed>0);
 ext.base.control=(ext.base.control&~0x100f100fU)|0x10001000U;ext.in_speed=ext.out_speed=123456;
 CHECK(tty_ioctl(slave,0x402c542b,&ext)==0&&tty_ioctl(slave,0x802c542a,&ext)==0&&ext.in_speed==123456&&ext.out_speed==123456);
 CHECK(tty_ioctl(slave,0x802c542a,(void *)1)==-14&&tty_ioctl(slave,0x402c542b,(void *)1)==-14);
 CHECK(tty_ioctl(slave,0x5402,&t)==0);
 PROGRESS("TTY_PHASE_TERMIOS");
 CHECK(SC(64,master,"ab\177c\n",5,0)==5&&SC(63,slave,text,sizeof(text)-1,0)==3&&equal(text,"ac\n"));
 CHECK(SC(64,slave,"output\n",7,0)==7);long n=tty_read_exact(master,text,8);CHECK(n==8);text[n]=0;CHECK(equal(text,"output\r\n"));
 struct lx_termios raw=t;raw.local&=~(1U|2U|8U|32768U);raw.cc[6]=1;raw.cc[5]=0;
 CHECK(tty_ioctl(slave,0x5402,&raw)==0&&tty_ioctl(slave,0x5401,&got)==0&&got.cc[6]==1&&got.cc[5]==0&&!(got.local&2));
 int nonblock=1;CHECK(tty_ioctl(slave,0x5421,&nonblock)==0&&SC(63,slave,text,1,0)==-11);
 CHECK(SC(64,master,"R",1,0)==1&&tty_read_exact(slave,text,1)==1&&text[0]=='R');nonblock=0;
 CHECK(tty_ioctl(slave,0x5421,&nonblock)==0&&tty_ioctl(slave,0x5402,&t)==0);PROGRESS("TTY_PHASE_RAW");
 u64 selection[2]={1ULL<<master,~0ULL};struct {long sec,nsec;} instant={0,0};
 CHECK(sc(72,master+1,(u64)selection,0,0,(u64)&instant,0)==0&&selection[0]==0);
 CHECK(sc(72,(u64)-1,0,0,0,0,0)==-22);
 u64 original=0,block=1ULL<<11,mask_bits=0,observed_mask=0;struct {u64 address,bytes;} mask_record={(u64)&mask_bits,8};
 CHECK(SC(135,0,&block,&original,8)==0);
 CHECK(sc(72,0,0,0,0,(u64)&instant,(u64)&mask_record)==0);
 CHECK(SC(135,0,0,&observed_mask,8)==0&&observed_mask==(original|block));
 mask_record.bytes=7;CHECK(sc(72,0,0,0,0,(u64)&instant,(u64)&mask_record)==-22);
 mask_record.bytes=8;mask_record.address=1;CHECK(sc(72,0,0,0,0,(u64)&instant,(u64)&mask_record)==-14);
 CHECK(SC(135,2,&original,0,8)==0);
 /* A readable pipe with events=0 must not disturb a writable PTY's poll. */
 int idle_pipe[2]={-1,-1};CHECK(SC(59,idle_pipe,0x80000,0,0)==0);
 CHECK(SC(64,idle_pipe[1],"P",1,0)==1);
 struct {int fd;short events,revents;} mixed[2]={{(int)master,5,0},{idle_pipe[0],0,0}};
 instant.sec=instant.nsec=0;
 long mixed_result=sc(73,(u64)mixed,2,(u64)&instant,0,8,0);
 number("TTY_MIXED_POLL_RESULT=",21,mixed_result);number("TTY_MIXED_POLL_MASTER=",21,mixed[0].revents);number("TTY_MIXED_POLL_PIPE=",19,mixed[1].revents);
 CHECK(mixed_result==1&&(mixed[0].revents&4)&&mixed[1].revents==0);
 long watch_child=SC(220,17,0,0,0);CHECK(watch_child>=0);
 if(!watch_child){
  CHECK(close(idle_pipe[0])==0);struct {long sec,nsec;} pause={0,200000000};
  CHECK(sc(73,0,0,(u64)&pause,0,8,0)==0&&close(idle_pipe[1])==0);
  SC(94,0,0,0,0);for(;;){}
 }
 CHECK(close(idle_pipe[1])==0);mixed[0].fd=-1;mixed[1].revents=0;instant.sec=2;instant.nsec=0;
 CHECK(sc(73,(u64)mixed,2,(u64)&instant,0,8,0)==1&&(mixed[1].revents&16));
 int watch_status=-1;CHECK(SC(260,watch_child,&watch_status,0,0)==watch_child&&watch_status==0);
 CHECK(close(idle_pipe[0])==0);
 PROGRESS("TTY_PHASE_SELECT");
 unsigned short size[4]={37,99,640,480},observed[4]={};CHECK(tty_ioctl(master,0x5414,size)==0&&tty_ioctl(slave,0x5413,observed)==0);
 for(unsigned i=0;i<4;i++)CHECK(size[i]==observed[i]);
 CHECK(tty_ioctl(slave,0x5401,(void *)1)==-14&&tty_ioctl(slave,0x5402,(void *)1)==-14&&tty_ioctl(-1,0x5401,&got)==-9);
 CHECK(tty_ioctl(1,0x5401,&got)==-25);locked=1;CHECK(tty_ioctl(master,0x40045431,&locked)==0&&open(path,0x902)==-5);
 locked=0;CHECK(tty_ioctl(master,0x40045431,&locked)==0);
 PROGRESS("TTY_PHASE_IO");
 long second=open("/dev/ptmx",0x902);int second_index=-1;CHECK(second>=0&&tty_ioctl(second,0x80045430,&second_index)==0&&second_index==1);
 CHECK(open("/dev/ptmx",0x902)==-28&&close(second)==0);
 CHECK(SC(34,-100,"/dev/independent",0755,0)==0);
 CHECK(sc(40,(u64)"devpts",(u64)"/dev/independent",(u64)"devpts",10,(u64)"newinstance,mode=0600,ptmxmode=0666",0)==0);
 long other=open("/dev/independent/ptmx",0x902);int other_index=-1;CHECK(other>=0&&tty_ioctl(other,0x80045430,&other_index)==0&&other_index==0);
 CHECK(close(other)==0&&SC(39,"/dev/independent",0,0,0)==0&&SC(35,-100,"/dev/independent",0x200,0)==0);
 PROGRESS("TTY_PHASE_INSTANCES");
 long child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){PROGRESS("TTY_CHILD_BEFORE_CLOSE");CHECK(close(master)==0);PROGRESS("TTY_CHILD_AFTER_CLOSE");long self=SC(172,0,0,0,0);CHECK(SC(157,0,0,0,0)==self);PROGRESS("TTY_CHILD_SESSION");
  CHECK(tty_ioctl(slave,0x540e,(void *)1)==0&&tty_ioctl(slave,0x540e,0)==0);PROGRESS("TTY_CHILD_CTTY");int group=0;CHECK(tty_ioctl(slave,0x540f,&group)==0&&group==self);
  long controlling=open("/dev/tty",0x102);CHECK(controlling>=0);PROGRESS("TTY_CHILD_CONTROLLING_OPEN");CHECK(SC(64,controlling,"CTTY_READY\n",11,0)==11);PROGRESS("TTY_CHILD_READY_SENT");char input[16]={};CHECK(SC(63,controlling,input,15,0)==9&&equal(input,"terminal\n"));PROGRESS("TTY_CHILD_INPUT_READ");
  /* A member loses only its own ctty; the session leader detaches the entire
   * session, preserving the open slave for a later TIOCSCTTY acquisition. */
  long member=SC(220,17,0,0,0);CHECK(member>=0);
  if(!member){CHECK(tty_ioctl(slave,0x5422,0)==0&&tty_ioctl(slave,0x540f,&group)==-25);CHECK(tty_ioctl(slave,0x540e,(void *)1)==-1);return 43;}
  int status=0;CHECK(SC(260,member,&status,0,0)==member&&status==(43<<8));
  CHECK(tty_ioctl(slave,0x540f,&group)==0&&group==self);
  u64 blocked=1|(1ULL<<17),pending=0,previous=0;
  CHECK(sc(135,0,(u64)&blocked,(u64)&previous,8,0,0)==0);
  CHECK(tty_ioctl(slave,0x5422,0)==0&&tty_ioctl(slave,0x540f,&group)==-25);
  CHECK(SC(136,&pending,8,0,0)==0&&(pending&blocked)==blocked);
  struct {u64 handler,flags,restorer,mask;} ignore={.handler=1};
  CHECK(sc(134,1,(u64)&ignore,0,8,0,0)==0&&sc(135,2,(u64)&previous,0,8,0,0)==0);
  CHECK(open("/dev/tty",0x102)==-6);
  CHECK(tty_ioctl(slave,0x540e,(void *)1)==0&&tty_ioctl(slave,0x540f,&group)==0&&group==self);
  CHECK(SC(64,controlling,"CTTY_PASS\n",10,0)==10&&close(controlling)==0);return 42;}
 struct {int fd;short events,revents;} poll={(int)master,1,0};struct {long sec,nsec;} timeout={5,0};
 PROGRESS("TTY_PARENT_POLL");CHECK(sc(73,(u64)&poll,1,(u64)&timeout,0,8,0)==1);PROGRESS("TTY_PARENT_POLL_DONE");
 n=tty_read_exact(master,text,12);CHECK(n==12);text[n]=0;CHECK(equal(text,"CTTY_READY\r\n"));
 CHECK(SC(64,master,"terminal\n",9,0)==9);
 PROGRESS("TTY_PARENT_INPUT_SENT");
 poll.revents=0;timeout.sec=5;timeout.nsec=0;CHECK(sc(73,(u64)&poll,1,(u64)&timeout,0,8,0)==1);
 n=tty_read_exact(master,text,11);CHECK(n==11);text[n]=0;CHECK(equal(text,"CTTY_PASS\r\n"));
 int status=0;CHECK(SC(260,child,&status,0,0)==child&&status==(42<<8));
 PROGRESS("TTY_PHASE_CTTY");
 long duplicate=SC(23,master,0,0,0);CHECK(duplicate>=0&&close(master)==0&&statx(path,&st)==0);
 CHECK(close(duplicate)==0&&statx(path,&st)==-2&&close(slave)==0);
 CHECK(SC(39,"/dev/pts",0,0,0)==0);
 PROGRESS("LINUX_DEVPTS_TTY_CORE_PASS");return 0;
}
static int devices_batch(void){
 int stage=198;struct statx root,node,again;struct statfs fs;char bytes[64];
 CHECK(SC(17,bytes,sizeof(bytes),0,0)==2&&equal(bytes,"/"));
 CHECK(SC(17,bytes,1,0,0)==-34&&SC(17,(void *)1,sizeof(bytes),0,0)==-14);
 struct {long sec,usec;} now={};struct {long sec,nsec;} clock={};int zone[2]={};
 CHECK(SC(169,&now,zone,0,0)==0&&now.sec>0&&now.usec>=0&&now.usec<1000000&&SC(113,0,&clock,0,0)==0&&clock.sec>=now.sec&&clock.sec-now.sec<2);
 CHECK(SC(169,(void *)1,0,0,0)==-14);unsigned ids[3]={1,2,3};
 CHECK(SC(148,&ids[0],&ids[1],&ids[2],0)==0&&ids[0]==0&&ids[1]==0&&ids[2]==0);
 CHECK(SC(150,&ids[0],&ids[1],&ids[2],0)==0&&ids[0]==0&&ids[1]==0&&ids[2]==0);
 CHECK(SC(148,(void *)1,&ids[1],&ids[2],0)==-14);
 CHECK(sc(40,(u64)"devtmpfs",(u64)"/dev",(u64)"devtmpfs",10,(u64)"mode=0755,size=4m",0)==0);
 CHECK(statx("/dev",&root)==0&&(root.mode&07777)==0755&&(root.attributes&0x2000));
 CHECK(SC(43,"/dev",&fs,0,0)==0&&fs.type==0x1021994&&!(fs.flags&4));
 const char *names[]={"/dev/null","/dev/zero","/dev/full","/dev/random","/dev/urandom","/dev/tty","/dev/console"};
 const unsigned majors[]={1,1,1,1,1,5,5},minors[]={3,5,7,8,9,0,1};
 for(unsigned i=0;i<7;i++)CHECK(statx(names[i],&node)==0&&(node.mode&0170000)==0020000&&node.rmaj==majors[i]&&node.rmin==minors[i]);
 long fd=open("/dev/null",2);CHECK(fd>=0&&SC(64,fd,"discard",7,0)==7&&SC(63,fd,bytes,sizeof(bytes),0)==0);
 /* A normal unmount cannot invalidate an open native device file. */
 CHECK(SC(39,"/dev",0,0,0)==-16&&close(fd)==0);
 fd=open("/dev/zero",0);CHECK(fd>=0);for(unsigned i=0;i<sizeof(bytes);i++)bytes[i]='x';
 CHECK(SC(63,fd,bytes,sizeof(bytes),0)==sizeof(bytes)&&close(fd)==0);for(unsigned i=0;i<sizeof(bytes);i++)CHECK(!bytes[i]);
 fd=open("/dev/full",2);CHECK(fd>=0&&SC(64,fd,"x",1,0)==-28&&SC(63,fd,bytes,sizeof(bytes),0)==sizeof(bytes)&&close(fd)==0);
 for(unsigned i=3;i<5;i++){fd=open(names[i],0);CHECK(fd>=0&&SC(63,fd,bytes,sizeof(bytes),0)==sizeof(bytes)&&close(fd)==0);}
 CHECK(SC(78,-100,"/dev/fd",bytes,sizeof(bytes))==13);
 CHECK(SC(78,-100,"/dev/stdin",bytes,sizeof(bytes))==15);
 long made=SC(34,-100,"/dev/shm",01777,0);CHECK(made==0||made==-17);
 CHECK(statx("/dev/shm",&node)==0&&statx("/dev/shm",&again)==0&&node.ino==again.ino);
 CHECK(mount("/dev/shm","size=1m,mode=1777",6)==0&&statx("/dev/shm",&node)==0&&node.mount!=root.mount);
 fd=open("/dev/shm/shared",0xc2);CHECK(fd>=0&&SC(64,fd,"device-mount",12,0)==12&&close(fd)==0);
 CHECK(SC(39,"/dev/shm",0,0,0)==0&&statx("/dev/shm/shared",&node)==-2);
 if(!made)CHECK(SC(35,-100,"/dev/shm",0x200,0)==0);
 CHECK(SC(34,-100,"/dev/private",0700,0)==0&&SC(53,-100,"/dev/private",0750,0)==0);
 CHECK(statx("/dev/private",&node)==0&&(node.mode&07777)==0750);
 CHECK(SC(36,"../null",-100,"/dev/private/discard",0)==0);
 fd=open("/dev/private/discard",2);CHECK(fd>=0&&SC(64,fd,"ok",2,0)==2&&close(fd)==0);
 CHECK(SC(35,-100,"/dev/private",0x200,0)==-39);
 CHECK(unlink("/dev/private/discard")==0&&SC(35,-100,"/dev/private",0x200,0)==0);
 PROGRESS("DEVICE_PHASE_NAMESPACE_PASS");
 int pty=pts_batch();if(pty)return pty;
 long directory=open("/dev",0x4000);CHECK(directory>=0);int found=0;
 for(int calls=0;calls<128;calls++){long n=SC(61,directory,data,sizeof(data),0);CHECK(n>=0);if(!n)break;
  for(long pos=0;pos<n;){unsigned record=(unsigned char)data[pos+16]|((unsigned char)data[pos+17]<<8);CHECK(record>=24&&pos+record<=n);if(equal(data+pos+19,"null")){CHECK(data[pos+18]==2);found++;}pos+=record;}}
 CHECK(found==1&&close(directory)==0&&SC(39,"/dev",0,0,0)==0);
 CHECK(sc(40,(u64)"devtmpfs",(u64)"/dev",(u64)"devtmpfs",14,(u64)"mode=0755,size=4m",0)==0);
 CHECK(open("/dev/null",2)==-13&&SC(39,"/dev",0,0,0)==0);
 PROGRESS("LINUX_DEVICE_MOUNT_CORE_PASS");return 0;
}
static int runtime_batch(void){
 int stage=197;struct statx proc,tmp,sys,leaf;struct statfs fs;
 CHECK(sc(40,(u64)"proc",(u64)"/proc",(u64)"proc",14,0,0)==0&&statx("/proc",&proc)==0);
 long target=open("/sys",0x200000|0x4000);CHECK(target>=0);char fdname[64];fd_path(fdname,target);
 CHECK(sc(40,(u64)"sysfs",(u64)fdname,(u64)"sysfs",14,0,0)==0&&statx("/sys",&sys)==0&&close(target)==0);
 CHECK(SC(43,"/sys",&fs,0,0)==0&&fs.type==0x62656572&&(sys.attributes&0x2000));
 char cpus[512];CHECK(read_file("/sys/devices/system/cpu/online",cpus,sizeof(cpus))>0);
 for(unsigned i=0;cpus[i];i++)CHECK((cpus[i]>='0'&&cpus[i]<='9')||cpus[i]=='-'||cpus[i]==','||cpus[i]=='\n');
 CHECK(statx("/sys/fs/cgroup",&leaf)==0&&(leaf.mode&0170000)==0040000);
 CHECK(statx("/sys/rdxnu-invented-device",&leaf)==-2);
 CHECK(mount("/tmp","size=1m,mode=1777",6)==0&&statx("/tmp",&tmp)==0);
 target=open("/tmp/reopen",0xc2);CHECK(target>=0&&SC(64,target,"held",4,0)==4);fd_path(fdname,target);
 struct statx original,linked;CHECK(statx("/tmp/reopen",&original)==0&&statx(fdname,&linked)==0&&linked.ino==original.ino&&linked.mount==original.mount);
 CHECK(sc(291,-100,(u64)fdname,0x4100,0x17ff,(u64)&linked,0)==0&&(linked.mode&0170000)==0120000);
 char linkname[64];long linkbytes=SC(78,-100,fdname,linkname,sizeof(linkname)-1);CHECK(linkbytes>0&&linkbytes<(long)sizeof(linkname));linkname[linkbytes]=0;CHECK(equal(linkname,"/tmp/reopen"));
 long descriptors=open("/proc/self/fd",0x4000);CHECK(descriptors>=0);int found_fd=0;
 for(int calls=0;calls<128;calls++){
  long bytes=SC(61,descriptors,data,sizeof(data),0);CHECK(bytes>=0);if(!bytes)break;
  for(long pos=0;pos<bytes;){unsigned record=(unsigned char)data[pos+16]|((unsigned char)data[pos+17]<<8);CHECK(record>=24&&pos+record<=bytes);
   const char *name=data+pos+19;if(*name>='0'&&*name<='9'){long number=field_number(&name);if(!*name&&number==target)found_fd++;}pos+=record;
  }
 }
 CHECK(found_fd==1&&close(descriptors)==0);
 CHECK(unlink("/tmp/reopen")==0);long reopened=open(fdname,0);CHECK(reopened>=0);char held[5]={0};
 CHECK(SC(63,reopened,held,4,0)==4&&equal(held,"held")&&SC(62,target,0,1,0)==4&&close(reopened)==0);
 CHECK(close(target)==0&&statx(fdname,&linked)==-2);
 CHECK(mount_record("/proc",proc.mount,0)&&mount_record("/sys",sys.mount,0)&&mount_record("/tmp",tmp.mount,0));
 CHECK(SC(34,-100,"/tmp/tree",0700,0)==0&&SC(34,-100,"/tmp/tree/leaf",0700,0)==0);
 CHECK(mount("/tmp/tree/leaf","size=1m",6)==0&&statx("/tmp/tree/leaf",&leaf)==0);
 CHECK(mount_record("/tmp/tree/leaf",leaf.mount,tmp.mount));
 CHECK(SC(38,-100,"/tmp/tree",-100,"/tmp/renamed")==0);
 CHECK(mount_record("/tmp/renamed/leaf",leaf.mount,tmp.mount));
 CHECK(SC(39,"/tmp/renamed/leaf",0,0,0)==0&&SC(35,-100,"/tmp/renamed/leaf",0x200,0)==0&&SC(35,-100,"/tmp/renamed",0x200,0)==0);
 CHECK(SC(34,-100,"/tmp/a b\\c",0700,0)==0&&mount("/tmp/a b\\c","size=1m",6)==0&&statx("/tmp/a b\\c",&leaf)==0);
 CHECK(mount_record("/tmp/a\\040b\\134c",leaf.mount,tmp.mount));
 CHECK(SC(39,"/tmp/a b\\c",0,0,0)==0&&SC(35,-100,"/tmp/a b\\c",0x200,0)==0);
 long length=read_file("/proc/self/mountinfo",data,sizeof(data));CHECK(length>0&&length<4096);
 char pieces[4096];long report=open("/proc/self/mountinfo",0);CHECK(report>=0);long used=0;
 while(used<4095){long n=SC(63,report,pieces+used,7,0);CHECK(n>=0);if(!n)break;used+=n;}pieces[used]=0;
 CHECK(used==length&&equal(pieces,data)&&SC(62,report,0,0,0)==0&&SC(63,report,pieces,7,0)==7&&close(report)==0);
 CHECK(sc(40,0,(u64)"/tmp",0,32|7,0,0)==0&&SC(43,"/tmp",&fs,0,0)==0&&(fs.flags&7)==7&&open("/tmp/denied",0xc2)==-30);
 CHECK(sc(40,0,(u64)"/tmp",0,32|6,0,0)==0);
 long fd=open("/tmp/restored",0xc2);CHECK(fd>=0&&close(fd)==0&&statx("/tmp",&leaf)==0&&leaf.mount==tmp.mount);
 CHECK(SC(39,"/tmp",0,0,0)==0&&read_file("/proc/self/mounts",data,sizeof(data))>0);
 char alias[32];CHECK(SC(78,-100,"/proc/mounts",alias,sizeof(alias))==11);alias[11]=0;CHECK(equal(alias,"self/mounts"));
 CHECK(SC(39,"/sys",0,0,0)==0&&SC(39,"/proc",0,0,0)==0);
 PROGRESS("LINUX_MOUNT_RUNTIME_BATCH_PASS");return 0;
}
static int path_batch(void){
 int stage=195;struct statx st,linkst;char text[16]={0};
 CHECK(SC(34,-100,"/tmp/nested",0700,0)==0&&SC(34,-100,"/tmp/nested",0700,0)==-17);
 long dir=open("/tmp/nested",0x4000);CHECK(dir>=0);
 CHECK(SC(34,dir,"child",0700,0)==0);
 long lockfile=open("/tmp/flock",0xc2),peer=open("/tmp/flock",2);CHECK(lockfile>=0&&peer>=0);
 CHECK(SC(32,lockfile,2|4,0,0)==0&&SC(32,peer,2|4,0,0)==-11);
 long shared=SC(23,lockfile,0,0,0);CHECK(shared>=0&&SC(32,shared,8,0,0)==0);
 CHECK(SC(32,peer,1|4,0,0)==0&&SC(32,lockfile,2|4,0,0)==-11);
 CHECK(SC(32,peer,8,0,0)==0&&SC(32,lockfile,3,0,0)==-22&&SC(32,2147483647,2,0,0)==-9);
 long pathlock=open("/tmp/flock",0x200000);CHECK(pathlock>=0&&SC(32,pathlock,2|4,0,0)==-9&&close(pathlock)==0);
 CHECK(close(shared)==0&&close(lockfile)==0&&close(peer)==0&&unlink("/tmp/flock")==0);
 char cwd[128];long saved=open("/",0x4000);CHECK(saved>=0);
 CHECK(SC(49,"/tmp/nested",0,0,0)==0&&SC(17,cwd,sizeof(cwd),0,0)==12&&equal(cwd,"/tmp/nested"));
 CHECK(SC(49,"child",0,0,0)==0&&SC(17,cwd,sizeof(cwd),0,0)==18&&equal(cwd,"/tmp/nested/child"));
 CHECK(SC(50,dir,0,0,0)==0&&SC(17,cwd,sizeof(cwd),0,0)==12&&equal(cwd,"/tmp/nested"));
 CHECK(SC(49,"missing",0,0,0)==-2&&SC(49,1,0,0,0)==-14&&SC(50,2147483647,0,0,0)==-9);
 CHECK(SC(50,saved,0,0,0)==0&&close(saved)==0);
 saved=open("/tmp/nested",0x204000);CHECK(saved>=0&&SC(50,saved,0,0,0)==0&&close(saved)==0);
 CHECK(SC(17,cwd,sizeof(cwd),0,0)==12&&equal(cwd,"/tmp/nested"));
 CHECK(SC(49,"/../../..",0,0,0)==0&&SC(17,cwd,sizeof(cwd),0,0)==2&&equal(cwd,"/"));
 CHECK(SC(53,dir,"child",0750,0)==0&&statx("/tmp/nested/child",&st)==0&&(st.mode&07777)==0750);
 CHECK(SC(52,dir,0710,0,0)==0&&statx("/tmp/nested",&st)==0&&(st.mode&07777)==0710);
 CHECK(sc(54,dir,(u64)"child",65534,65534,0,0)==0&&statx("/tmp/nested/child",&st)==0&&st.uid==65534&&st.gid==65534);
 CHECK(sc(54,dir,(u64)"child",0,0,0,0)==0&&SC(55,dir,0,0,0)==0);
 long file=open("/tmp/nested/source",0xc2);CHECK(file>=0&&SC(64,file,"real",4,0)==4&&close(file)==0);
 CHECK(SC(36,"source",dir,"symbol",0)==0&&SC(78,dir,"symbol",text,sizeof(text))==6);
 CHECK(text[0]=='s'&&text[5]=='e');
 CHECK(sc(37,dir,(u64)"source",dir,(u64)"hard",0,0)==0);
 CHECK(statx("/tmp/nested/source",&st)==0&&statx("/tmp/nested/hard",&linkst)==0&&st.ino==linkst.ino&&st.nlink==2);
 CHECK(sc(276,dir,(u64)"source",dir,(u64)"hard",1,0)==-17);
 CHECK(SC(38,dir,"hard",dir,"renamed")==0&&statx("/tmp/nested/hard",&linkst)==-2);
 char entries[32];int total=0;long first_cookie=0;
 for(int calls=0;calls<16;calls++){
  long bytes=SC(61,dir,entries,sizeof(entries),0);CHECK(bytes>=0&&bytes<=32);if(!bytes)break;
  unsigned length=(unsigned char)entries[16]|((unsigned char)entries[17]<<8);
  CHECK(length==bytes&&length>=24&&((unsigned char)entries[18]==4||(unsigned char)entries[18]==8||(unsigned char)entries[18]==10));
  long cookie=*(long *)(void *)(entries+8);CHECK(cookie!=0);if(!total)first_cookie=cookie;total++;
 }
 CHECK(total==6&&SC(62,dir,first_cookie,0,0)==first_cookie&&SC(61,dir,entries,sizeof(entries),0)>0);
 CHECK(SC(62,dir,0,0,0)==0&&SC(61,dir,entries,1,0)==-22);
 CHECK(SC(35,dir,"child",0x200,0)==0&&SC(35,dir,"symbol",0,0)==0&&SC(35,dir,"renamed",0,0)==0&&SC(35,dir,"source",0,0)==0);
 CHECK(close(dir)==0&&SC(35,-100,"/tmp/nested",0x200,0)==0);
 /* Long records must preserve the native cursor on short buffers and copy
  * faults, then return the complete name and a replayable opaque cookie. */
 CHECK(SC(34,-100,"/tmp/longdir",0700,0)==0);
 dir=open("/tmp/longdir",0x4000);CHECK(dir>=0);
 char name[256];for(int i=0;i<255;i++)name[i]='a'+i%26;name[255]=0;
 file=SC(56,dir,name,0xc2,0600);CHECK(file>=0&&close(file)==0);
 char wide[512];int seen=0;
 for(int calls=0;calls<8;calls++){
  long start=SC(62,dir,0,1,0);CHECK(start>=0);
  long bytes=SC(61,dir,entries,sizeof(entries),0);
  if(bytes==-22){
   CHECK(SC(62,dir,0,1,0)==start);
   CHECK(SC(61,dir,1,sizeof(wide),0)==-14&&SC(62,dir,0,1,0)==start);
   bytes=SC(61,dir,wide,sizeof(wide),0);CHECK(bytes>=280);
   unsigned length=(unsigned char)wide[16]|((unsigned char)wide[17]<<8);CHECK(length==bytes);
   for(int i=0;i<256;i++)CHECK(wide[19+i]==name[i]);seen++;
  }else{CHECK(bytes>=0);if(!bytes)break;}
 }
 CHECK(seen==1&&SC(35,dir,name,0,0)==0&&close(dir)==0&&SC(35,-100,"/tmp/longdir",0x200,0)==0);
 PROGRESS("LINUX_MOUNT_PATH_BATCH_PASS");return 0;
}
static int proc_batch(void){
 int stage=196;struct statx before,root;struct statfs fs;char text[1024];
 CHECK(statx("/proc",&before)==0&&!(before.attributes&0x2000));
 CHECK(sc(40,(u64)"proc",(u64)"/proc",(u64)"proc",14,(u64)"",0)==0);
 CHECK(statx("/proc",&root)==0&&(root.attributes&0x2000)&&root.mount!=before.mount);
 CHECK(SC(43,"/proc",&fs,0,0)==0&&fs.type==0x9fa0);
 const char *overflow[]={"/proc/sys/kernel/overflowuid","/proc/sys/kernel/overflowgid"};
 for(unsigned i=0;i<sizeof(overflow)/sizeof(overflow[0]);i++){
  long id_length=read_file(overflow[i],text,sizeof(text)-1);CHECK(id_length==6);
  text[id_length]=0;CHECK(equal(text,"65534\n"));
 }
 long command=open("/proc/cmdline",0);CHECK(command>=0);
 long command_length=read_file("/proc/cmdline",data,sizeof(data));CHECK(command_length>0&&command_length<=4095&&data[command_length-1]=='\n');
 for(long at=0;at<command_length;at++){char byte=0;CHECK(SC(63,command,&byte,1,0)==1&&byte==data[at]);}
 CHECK(SC(63,command,text,1,0)==0&&SC(62,command,0,0,0)==0&&SC(63,command,text,1,0)==1&&text[0]==data[0]);
 CHECK(close(command)==0);
 number("PROC_CMDLINE_LENGTH=",20,command_length);
 long pid=SC(172,0,0,0,0),length=SC(78,-100,"/proc/self",text,sizeof(text));CHECK(length>0&&length<16);
 long visible=0;for(int i=0;i<length;i++){CHECK(text[i]>='0'&&text[i]<='9');visible=visible*10+text[i]-'0';}CHECK(visible==pid);
 long fd=open("/proc/self/uid_map",0);CHECK(fd>=0);length=SC(63,fd,text,sizeof(text)-1,0);CHECK(length>0&&close(fd)==0);
 unsigned fields=0;u64 values[3]={0};for(int i=0;i<length;){if(text[i]==' '||text[i]=='\t'||text[i]=='\n'){i++;continue;}CHECK(fields<3&&text[i]>='0'&&text[i]<='9');while(i<length&&text[i]>='0'&&text[i]<='9')values[fields]=values[fields]*10+text[i++]-'0';fields++;}
 CHECK(fields==3&&values[0]==0&&values[1]==0&&values[2]==4294967295UL);
 fd=open("/proc/self/status",0);CHECK(fd>=0);length=SC(63,fd,text,sizeof(text)-1,0);CHECK(length>0&&close(fd)==0);text[length]=0;
 int found=0;for(int i=0;i+5<length;i++)if((!i||text[i-1]=='\n')&&text[i]=='P'&&text[i+1]=='i'&&text[i+2]=='d'&&text[i+3]==':'&&text[i+4]=='\t'){
  long value=0;for(int j=i+5;j<length&&text[j]>='0'&&text[j]<='9';j++)value=value*10+text[j]-'0';CHECK(value==pid);found++;
 }CHECK(found==1);
 fd=open("/proc",0x4000);CHECK(fd>=0&&SC(44,fd,&fs,0,0)==0&&fs.type==0x9fa0);
 found=0;int found_cmdline=0;for(int calls=0;calls<128;calls++){
  length=SC(61,fd,text,sizeof(text),0);CHECK(length>=0&&length<=(long)sizeof(text));if(!length)break;
  for(int offset=0;offset<length;){unsigned record=(unsigned char)text[offset+16]|((unsigned char)text[offset+17]<<8);CHECK(record>=24&&offset+record<=length);
   char *name=text+offset+19;if(name[0]=='s'&&name[1]=='e'&&name[2]=='l'&&name[3]=='f'&&!name[4])found++;if(equal(name,"cmdline"))found_cmdline++;offset+=record;
  }
 }CHECK(found==1&&found_cmdline==1&&SC(39,"/proc",0,0,0)==-16&&close(fd)==0);
 CHECK(SC(39,"/proc",0,0,0)==0&&statx("/proc",&root)==0&&root.mount==before.mount&&!(root.attributes&0x2000));
 CHECK(statx("/proc/self/status",&root)==-2);
 PROGRESS("LINUX_PROC_VFS_CORE_PASS");return 0;
}
long probe_main(void){
 PROGRESS("MOUNT_PHASE_BEGIN");
 int stage=190;struct statx before,root,sx,other;struct statfs fs,byfd;char buffer[8]={0};
 struct {u64 left;struct sysinfo_data info;u64 right;} host={.left=0x123,.right=0x456};
 CHECK(SC(179,&host.info,0,0,0)==0&&host.left==0x123&&host.right==0x456);
 CHECK(host.info.uptime>=0&&host.info.procs>0&&host.info.mem_unit>0&&host.info.totalram>0&&host.info.freeram<=host.info.totalram&&host.info.freeswap<=host.info.totalswap);
 CHECK(SC(179,1,0,0,0)==-14&&SC(179,0,0,0,0)==-14);
 number("SYSINFO_TOTAL_BYTES=",sizeof("SYSINFO_TOTAL_BYTES=")-1,(long)(host.info.totalram*host.info.mem_unit));
 CHECK(statx("/tmp",&before)==0&&(before.attributes_mask&0x2000)&&!(before.attributes&0x2000));
 PROGRESS("MOUNT_PHASE_STATX_PASS");
 long mounted=mount("/tmp","size=1m,nr_inodes=64,mode=1777",6);
 CHECK(mounted==0);PROGRESS("MOUNT_PHASE_PUBLISHED");
 CHECK(statx("/tmp",&root)==0&&(root.attributes&0x2000)&&root.mount!=before.mount);
 CHECK((root.mode&07777)==01777&&root.uid==0&&root.gid==0);
 CHECK(statx("/tmp/underlying",&sx)==-2);
 CHECK(SC(43,"/tmp",&fs,0,0)==0&&fs.type==0x1021994&&(fs.flags&6)==6);
 CHECK(fs.bsize>0&&fs.blocks*(u64)fs.bsize==1048576&&fs.bfree<=fs.blocks&&fs.namelen==255);
 long dir=open("/tmp",0x200000|0x4000); /* O_PATH|O_DIRECTORY */
 CHECK(dir>=0&&SC(44,dir,&byfd,0,0)==0&&byfd.type==fs.type&&byfd.fsid[0]==fs.fsid[0]&&byfd.fsid[1]==fs.fsid[1]);
 CHECK(sc(291,dir,(u64)"",0x5000,0x17ff,(u64)&sx,0)==0&&sx.mount==root.mount&&(sx.attributes&0x2000));
 long busy=SC(39,"/tmp",0,0,0);number("MOUNT_BUSY_RESULT=",18,busy);
 CHECK(busy==-16&&close(dir)==0);
 long upper=open("/tmp/Case",0xc2),lower=open("/tmp/case",0xc2);
 CHECK(upper>=0&&lower>=0&&SC(64,upper,"upper",5,0)==5&&SC(64,lower,"lower",5,0)==5);
 CHECK(statx("/tmp/Case",&sx)==0&&statx("/tmp/case",&other)==0&&sx.ino!=other.ino&&!(sx.attributes&0x2000));
 PROGRESS("MOUNT_PERMISSION_READY");char release=0;CHECK(SC(63,3,&release,1,0)==1&&release=='P');
 CHECK(close(upper)==0&&close(lower)==0&&unlink("/tmp/Case")==0&&unlink("/tmp/case")==0);
 int paths=path_batch();if(paths)return paths;

 PROGRESS("MOUNT_PHASE_METADATA_PASS");
 stage=191;long fd=open("/tmp/shared",0xc2);CHECK(fd>=0&&SC(46,fd,16384,0,0)==0);
 long address=sc(222,0,16384,3,1,fd,0);CHECK(address>0);volatile char *map=(volatile char *)address;map[0]='A';
 long child=SC(220,17,0,0,0);CHECK(child>=0);
 if(!child){CHECK(map[0]=='A');map[0]='B';return 33;}
 int status=0;CHECK(SC(260,child,&status,0,0)==child&&status==(33<<8)&&map[0]=='B');
 CHECK(SC(62,fd,0,0,0)==0&&SC(63,fd,buffer,1,0)==1&&buffer[0]=='B');
 CHECK(unlink("/tmp/shared")==0&&statx("/tmp/shared",&sx)==-2&&map[0]=='B');
 CHECK(SC(215,address,16384,0,0)==0&&close(fd)==0);

 PROGRESS("MOUNT_PHASE_SHARED_PASS");
 stage=192;fd=open("/tmp/quota",0xc2);CHECK(fd>=0);u64 written=0;long n=0;
 for(int i=0;i<256;i++){n=SC(64,fd,data,sizeof(data),0);if(n<0)break;CHECK(n>0);written+=n;}
 CHECK(n==-28&&written==1048576);
 CHECK(SC(44,fd,&byfd,0,0)==0&&byfd.bfree<fs.bfree);
 CHECK(close(fd)==0&&unlink("/tmp/quota")==0);
 CHECK(SC(39,"/tmp",0,0,0)==0&&statx("/tmp",&sx)==0&&sx.mount==before.mount&&!(sx.attributes&0x2000));
 CHECK(statx("/tmp/underlying",&sx)==0);

 PROGRESS("MOUNT_PHASE_QUOTA_PASS");
 stage=193;CHECK(mount("/tmp","size=1m,nr_inodes=8,mode=0700,uid=65534,gid=65534",6)==0);
 CHECK(statx("/tmp",&sx)==0&&(sx.mode&07777)==0700&&sx.uid==65534&&sx.gid==65534);
 u64 remount_id=sx.mount;
 CHECK(statx("/tmp/quota",&sx)==-2&&statx("/tmp/shared",&sx)==-2);
 CHECK(mount("/run","size=1m,mode=0755",6)==0&&statx("/run",&other)==0&&(other.attributes&0x2000)&&other.mount!=remount_id);
 CHECK(SC(39,"/run",0,0,0)==0);
 int count=0;for(int i=0;i<64;i++){char path[]="/tmp/i00";path[6]='0'+i/10;path[7]='0'+i%10;long f=open(path,0xc2);if(f==-28)break;CHECK(f>=0&&close(f)==0);count++;}
 CHECK(count==7&&SC(39,"/tmp",0,0,0)==0);

 PROGRESS("MOUNT_PHASE_INODES_PASS");
 stage=194;long readonly_result=mount("/tmp","size=1m,mode=1777",7);
 number("MOUNT_READONLY_RESULT=",22,readonly_result);CHECK(readonly_result==0);
 CHECK(SC(43,"/tmp",&fs,0,0)==0&&(fs.flags&7)==7&&open("/tmp/denied",0xc2)==-30);
 CHECK(SC(39,"/tmp",0,0,0)==0);
 CHECK(mount("/tmp","unknown=1",0)==-22&&mount("/tmp","mode=888",0)==-22&&mount("/tmp","uid=1k",0)==-22&&mount("/tmp","mode=17k",0)==-22);
 CHECK(statx("/tmp",&sx)==0&&!(sx.attributes&0x2000)&&sx.mount==before.mount);
 CHECK(SC(39,"/tmp",0,0,0)==-22);
 CHECK(mount("/absent","size=1m",0)==-2&&SC(43,"/absent",&fs,0,0)==-2&&SC(44,-1,&fs,0,0)==-9);
 CHECK(sc(40,1,(u64)"/tmp",(u64)"tmpfs",0,0,0)==-14);
 CHECK(SC(43,"/tmp",1,0,0)==-14&&mount("/tmp",(void *)1,0)==-14);
 int proc=proc_batch();if(proc)return proc;
 int devices=devices_batch();if(devices)return devices;
 int runtime=runtime_batch();if(runtime)return runtime;
 static const char pass[]="LINUX_TMPFS_MOUNT_PASS\n";CHECK(SC(64,1,pass,sizeof(pass)-1,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nbl probe_main\nmov x8,#94\nsvc #0\nb .\n");
