/* Same raw Linux ELF on the reference kernel and native XNU personality. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=0,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e))
#define CHECK(e) do{if(!(e)){static const char m[]="CGROUP_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0);return 201;}}while(0)
static U length(const char *s){U n=0;while(s[n])n++;return n;}
static int same(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int contains(const char *a,const char *b){for(;*a;a++){U i=0;while(b[i]&&a[i]==b[i])i++;if(!b[i])return 1;}return 0;}
static long readfile(const char *path,char *text,U capacity)
{long fd=S(56,-100,path,0,0,0);if(fd<0)return fd;long got=S(63,fd,text,capacity-1,0,0);S(57,fd,0,0,0,0);if(got>=0)text[got]=0;return got;}
static long writefile_flags(const char *path,const char *text,unsigned flags)
{long fd=S(56,-100,path,flags,0666,0);if(fd<0)return fd;long got=S(64,fd,text,length(text),0,0);S(57,fd,0,0,0,0);return got;}
static long writefile(const char *path,const char *text)
{return writefile_flags(path,text,1);}
static int empty_group(void)
{char text[4096];for(unsigned i=0;i<200;i++){if(readfile("/cg/rdxnu-test/cgroup.events",text,sizeof(text))>0&&contains(text,"populated 0\n"))return 1;
 struct {long sec,nsec;} delay={0,10000000};S(73,0,0,&delay,0,0);}return 0;}
static int own_membership(void)
{
 char text[4096],pid[24],reversed[24];U value=(U)S(172,0,0,0,0,0),digits=0,used=0;
 do{reversed[digits++]='0'+value%10;value/=10;}while(value);
 while(digits)pid[used++]=reversed[--digits];pid[used++]='\n';pid[used]=0;
 CHECK(readfile("/cg/rdxnu-test/cgroup.procs",text,sizeof(text))>0&&contains(text,pid));return 0;
}
static int directory_entries(void)
{
 long fd=S(56,-100,"/cg/rdxnu-test",0x4000,0,0);CHECK(fd>=0);
 char bytes[4096];int nested=0,procs=0;
 for(unsigned calls=0;calls<16;calls++){long count=S(61,fd,bytes,sizeof(bytes),0,0);CHECK(count>=0);if(!count)break;
  for(U at=0;at<(U)count;){unsigned record=(unsigned char)bytes[at+16]|((unsigned char)bytes[at+17]<<8);
   CHECK(record>=24&&at+record<=(U)count&&bytes[at+record-1]==0);
   if(same(bytes+at+19,"nested"))nested++;if(same(bytes+at+19,"cgroup.procs"))procs++;at+=record;}}
 CHECK(S(57,fd,0,0,0,0)==0&&nested==1&&procs==1);return 0;
}
static int child_check(void)
{char text[4096];CHECK(readfile("/proc/self/cgroup",text,sizeof(text))>0&&same(text,"0::/rdxnu-test\n"));return 0;}

static int delegate_node(const char *path)
{
 long fd=S(56,-100,path,0x280000,0,0);
 CHECK(fd>=0);
 CHECK(S(54,fd,"",65534,65534,0x1000)==0&&S(57,fd,0,0,0,0)==0);
 return 0;
}

static int delegated_groups(void)
{
 CHECK(S(53,-100,"/",0755,0,0)==0);
 CHECK(S(34,-100,"/cg/delegate",0755,0,0)==0);
 CHECK(S(34,-100,"/cg/other",0755,0,0)==0);
 CHECK(delegate_node("/cg/delegate")==0&&delegate_node("/cg/delegate/cgroup.procs")==0);
 CHECK(delegate_node("/cg/other/cgroup.procs")==0);
 union {U align;unsigned bytes[64];} stat={};
 CHECK(S(291,-100,"/cg/delegate/cgroup.events",0,0x18,&stat)==0);
 CHECK(stat.bytes[5]==0&&stat.bytes[6]==0);
 CHECK(S(291,-100,"/cg/delegate/cgroup.procs",0,0x18,&stat)==0);
 CHECK(stat.bytes[5]==65534&&stat.bytes[6]==65534);
 long child=S(220,17,0,0,0,0);
 CHECK(child>=0);
 if(!child){
  CHECK(writefile("/cg/delegate/cgroup.procs","0\n")==2);
  CHECK(S(159,0,0,0,0,0)==0&&S(144,65534,0,0,0,0)==0&&S(146,65534,0,0,0,0)==0);
  CHECK(S(34,-100,"/cg/delegate/inner",0755,0,0)==0);
  CHECK(writefile("/cg/delegate/inner/cgroup.procs","0\n")==2);
  CHECK(writefile("/cg/other/cgroup.procs","0\n")==-13);
  CHECK(writefile("/cg/delegate/cgroup.procs","0\n")==2);
  CHECK(S(35,-100,"/cg/delegate/inner",0x200,0,0)==0);
  S(94,0,0,0,0,0);for(;;){}
 }
 int status=-1;
 CHECK(S(260,child,&status,0,0,0)==child&&status==0);
 CHECK(S(35,-100,"/cg/delegate",0x200,0,0)==0);
 CHECK(S(35,-100,"/cg/other",0x200,0,0)==0);
 return 0;
}
static long cpu_stat_usage(const char *path)
{
    char text[1024];
    if (readfile(path, text, sizeof(text)) <= 0) return -1;
    const char key[] = "usage_usec ";
    for (unsigned i = 0; i < sizeof(key) - 1; i++) {
        if (text[i] != key[i]) return -1;
    }
    if (!contains(text, "\nuser_usec ") || !contains(text, "\nsystem_usec ")) return -1;
    U value = 0;
    for (const char *p = text + sizeof(key) - 1; *p >= '0' && *p <= '9'; p++) {
        value = value * 10 + (unsigned)(*p - '0');
    }
    return (long)value;
}

static int cpu_accounting(void)
{
    const char parent[]="/cg/cpu-account";
    const char child[]="/cg/cpu-account/child";
    const char parent_stat[]="/cg/cpu-account/cpu.stat";
    const char child_stat[]="/cg/cpu-account/child/cpu.stat";
    CHECK(S(34,-100,parent,0755,0,0)==0);
    CHECK(S(34,-100,child,0755,0,0)==0);
    CHECK(cpu_stat_usage(parent_stat)==0&&cpu_stat_usage(child_stat)==0);
    for (unsigned migrate=0; migrate<2; migrate++) {
        long worker=S(220,17,0,0,0,0);
        CHECK(worker>=0);
        if (!worker) {
            CHECK(writefile("/cg/cpu-account/child/cgroup.procs","0\n")==2);
            struct {long sec,nsec;} start,now;
            CHECK(S(113,2,&start,0,0,0)==0);
            for (unsigned sample=0;sample<2000000;sample++) {
                CHECK(S(113,2,&now,0,0,0)==0);
                if ((now.sec-start.sec)*1000000000L+now.nsec-start.nsec>20000000) break;
            }
            CHECK(cpu_stat_usage(child_stat)>=5000);
            if (migrate) CHECK(writefile("/cg/cgroup.procs","0\n")==2);
            S(94,0,0,0,0,0);
            return 202;
        }
        int status=-1;
        CHECK(S(260,worker,&status,0,0,0)==worker&&status==0);
    }
    long child_total=cpu_stat_usage(child_stat);
    long parent_total=cpu_stat_usage(parent_stat);
    CHECK(child_total>=10000&&parent_total>=child_total);
    CHECK(S(35,-100,child,0x200,0,0)==0);
    CHECK(cpu_stat_usage(parent_stat)>=parent_total);
    CHECK(S(35,-100,parent,0x200,0,0)==0);
    return 0;
}

extern long pid_test_thread(void *,long);
__asm__(".text\n"
        "pid_test_thread:\n"
        "mov x9,x1\n"
        "mov x1,x0\n"
        "mov x0,#0xf00\n"
        "movk x0,#1,lsl #16\n"
        "mov x2,xzr\nmov x3,xzr\nmov x4,xzr\n"
        "mov x8,#220\nsvc #0\n"
        "cbz x0,1f\nret\n"
        "1: sub sp,sp,#16\n"
        "mov x0,x9\nmov x1,sp\nmov x2,#1\nmov x8,#63\nsvc #0\n"
        "mov x0,#0\nmov x8,#93\nsvc #0\n"
        "b .\n");

static int pids_controller(void)
{
    const char parent[]="/cg/pids-test";
    const char leaf[]="/cg/pids-test/leaf";
    const char current[]="/cg/pids-test/pids.current";
    const char leaf_max[]="/cg/pids-test/leaf/pids.max";
    char text[128];
    CHECK(readfile("/cg/cgroup.controllers",text,sizeof(text))>0&&contains(text,"pids"));
    CHECK(S(34,-100,parent,0755,0,0)==0&&S(34,-100,leaf,0755,0,0)==0);
    CHECK(readfile(current,text,sizeof(text))==-2);
    CHECK(writefile_flags("/cg/cgroup.subtree_control","+pids\n",0x80241)==6);
    CHECK(readfile("/cg/cgroup.type",text,sizeof(text))>0);
    int threaded=same(text,"domain threaded\n");
    if(threaded)CHECK(writefile("/cg/pids-test/cgroup.type","threaded\n")==9);
    CHECK(writefile("/cg/pids-test/cgroup.subtree_control","+pids\n")==6);
    if(threaded)CHECK(writefile("/cg/pids-test/leaf/cgroup.type","threaded\n")==9);
    CHECK(writefile("/cg/cgroup.subtree_control","-pids\n")==-16);
    CHECK(readfile(leaf_max,text,sizeof(text))==4&&same(text,"max\n"));
    CHECK(writefile("/cg/pids-test/pids.max","2\n")==2);
    long truncate=S(56,-100,"/cg/pids-test/pids.max",0x80241,0666,0);
    CHECK(truncate>=0&&S(57,truncate,0,0,0,0)==0);
    CHECK(readfile("/cg/pids-test/pids.max",text,sizeof(text))==2&&same(text,"2\n"));
    CHECK(writefile(leaf_max,"0\n")==2);
    CHECK(writefile("/cg/pids-test/leaf/cgroup.procs","0\n")==2);
    CHECK(readfile(current,text,sizeof(text))==2&&same(text,"1\n"));
    CHECK(S(220,17,0,0,0,0)==-11);
    CHECK(readfile("/cg/pids-test/leaf/pids.events",text,sizeof(text))>0&&same(text,"max 1\n"));
    CHECK(writefile(leaf_max,"max\n")==4);
    int pipefd[2];
    CHECK(S(59,pipefd,0,0,0,0)==0);
    _Alignas(16) static char stack[16384];
    CHECK(pid_test_thread(stack+sizeof(stack),pipefd[0])>0);
    CHECK(readfile(current,text,sizeof(text))==2&&same(text,"2\n"));
    CHECK(S(220,17,0,0,0,0)==-11);
    CHECK(pid_test_thread(stack+sizeof(stack),pipefd[0])==-11);
    long local=readfile("/cg/pids-test/pids.events.local",text,sizeof(text));
    if(local==-2){ /* Linux before hierarchical pids.events. */
        CHECK(readfile("/cg/pids-test/leaf/pids.events",text,sizeof(text))>0&&same(text,"max 3\n"));
    }else{
        CHECK(local>0&&same(text,"max 2\n"));
        CHECK(readfile("/cg/pids-test/pids.events",text,sizeof(text))>0&&same(text,"max 3\n"));
    }
    CHECK(S(64,pipefd[1],"x",1,0,0)==1);
    for(unsigned attempt=0;attempt<200;attempt++){
        CHECK(readfile(current,text,sizeof(text))==2);
        if(same(text,"1\n"))break;
        struct {long sec,nsec;} delay={0,10000000};S(73,0,0,&delay,0,0);
    }
    CHECK(same(text,"1\n"));
    CHECK(S(57,pipefd[0],0,0,0,0)==0&&S(57,pipefd[1],0,0,0,0)==0);
    long child=S(220,17,0,0,0,0);CHECK(child>=0);
    if(!child){S(94,0,0,0,0,0);for(;;){}}
    int status=-1;CHECK(S(260,child,&status,0,0,0)==child&&status==0);
    CHECK(readfile(current,text,sizeof(text))==2&&same(text,"1\n"));
    CHECK(writefile("/cg/cgroup.procs","0\n")==2);
    CHECK(readfile(current,text,sizeof(text))==2&&same(text,"0\n"));
    CHECK(writefile("/cg/pids-test/cgroup.subtree_control","-pids\n")==6);
    CHECK(readfile(leaf_max,text,sizeof(text))==-2);
    CHECK(S(35,-100,leaf,0x200,0,0)==0&&S(35,-100,parent,0x200,0,0)==0);
    static const char pass[]="LINUX_CGROUP_PIDS_PASS\n";
    CHECK(S(64,1,pass,sizeof(pass)-1,0,0)==sizeof(pass)-1);
    return 0;
}

#ifdef RD_CGROUP_NOTIFY
#include "notify_probe.h"
#endif
#ifdef RD_CGROUP_TOPOLOGY
#include "topology_probe.h"
#endif
int cgroup_main(long argc,char **argv)
{
 if(argc>1&&same(argv[1],"child"))return child_check();
 CHECK(S(40,"proc","/proc","proc",0,0)==0);
#ifdef RD_CGROUP_TOPOLOGY
 CHECK(topology_mounts()==0);
#endif
 CHECK(S(40,"cgroup2","/cg","cgroup2",14,"nsdelegate,memory_recursiveprot")==0);
 U stat[16]={};CHECK(S(43,"/cg",stat,0,0,0)==0&&stat[0]==0x63677270);
 char text[4096];CHECK(readfile("/proc/self/cgroup",text,sizeof(text))>0&&same(text,"0::/\n"));
 CHECK(S(34,-100,"/cg/rdxnu-test",0755,0,0)==0);
 CHECK(S(34,-100,"/cg/rdxnu-test/nested",0755,0,0)==0);
 CHECK(directory_entries()==0);
 CHECK(readfile("/cg/cgroup.stat",text,sizeof(text))>0&&contains(text,"nr_descendants 2\n"));
 CHECK(empty_group());
#ifdef RD_CGROUP_NOTIFY
 CHECK(notify_start()==0&&notify_child_lifecycle()==0);
#endif
 CHECK(writefile("/cg/rdxnu-test/cgroup.procs","0\n")==2);
 CHECK(child_check()==0);
 CHECK(own_membership()==0);
 CHECK(readfile("/cg/rdxnu-test/cgroup.events",text,sizeof(text))>0&&contains(text,"populated 1\n"));
#ifdef RD_CGROUP_NOTIFY
 CHECK(notify_event(2)==0);
#endif
 CHECK(S(35,-100,"/cg/rdxnu-test",0x200,0,0)==-16);
 CHECK(S(35,-100,"/cg/rdxnu-test/nested",0x200,0,0)==0);
 CHECK(S(35,-100,"/cg/rdxnu-test",0x200,0,0)==-16);
 long child=S(220,17,0,0,0,0);CHECK(child>=0);
 if(!child){CHECK(child_check()==0);char *args[]={"/probe","child",0},*env[]={0};S(221,args[0],args,env,0,0);return 202;}
 int status=-1;CHECK(S(260,child,&status,0,0,0)==child&&status==0);
#ifdef RD_CGROUP_NOTIFY
 CHECK(notify_none()==0);
#endif
 CHECK(writefile("/cg/cgroup.procs","0\n")==2);
 CHECK(empty_group());
#ifdef RD_CGROUP_NOTIFY
 CHECK(notify_event(2)==0&&notify_finish()==0);
#endif
 CHECK(S(35,-100,"/cg/rdxnu-test",0x200,0,0)==0);
 CHECK(delegated_groups()==0);
 CHECK(cpu_accounting()==0);
 CHECK(pids_controller()==0);
 CHECK(readfile("/cg/cgroup.stat",text,sizeof(text))>0&&contains(text,"nr_descendants 0\n"));
 CHECK(S(39,"/cg",0,0,0,0)==0&&S(39,"/proc",0,0,0,0)==0);
#ifdef RD_CGROUP_NOTIFY
 static const char notice[]="LINUX_CGROUP_INOTIFY_PASS\n";CHECK(S(64,1,notice,sizeof(notice)-1,0,0)==sizeof(notice)-1);
#endif
 static const char pass[]="LINUX_CGROUP_HIERARCHY_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nldr x0,[sp]\nadd x1,sp,#8\nbl cgroup_main\nmov x8,#94\nsvc #0\nb .\n");
