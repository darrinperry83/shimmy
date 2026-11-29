#define _GNU_SOURCE
/* Extend the shim's saved-ID/no-partial-mutation and getgroups contracts
 * into real native transitions, filesystem checks, fork and exec. */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <time.h>
#include <signal.h>
#include <sys/auxv.h>
#include <linux/capability.h>
#include <grp.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"IDENTITY_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
extern long rd_clone_vfork(unsigned long,void *,int (*)(void *),void *);
static unsigned char child_stack[65536] __attribute__((aligned(16)));
static char executable_path[]="/var/tmp/identity-setid-XXXXXX",group_path[]="/tmp/identity-group-XXXXXX";
static void cleanup_files(void){unlink(executable_path);unlink(group_path);}
static volatile sig_atomic_t interrupted;
static void interrupt_sleep(int signal){(void)signal;interrupted++;}
static long long ns(struct timespec t){return (long long)t.tv_sec*1000000000LL+t.tv_nsec;}
static int ids(int user,unsigned r,unsigned e,unsigned s)
{
    unsigned got[3]={};int ret=user?getresuid(got,got+1,got+2):getresgid(got,got+1,got+2);
    return !ret&&got[0]==r&&got[1]==e&&got[2]==s;
}
static int groups_unchanged(void)
{gid_t g[16]={};return getgroups(16,g)==2&&g[0]==30012&&g[1]==30013;}
static int child_case(int which,int native,const char *program)
{
    CHECK(prctl(PR_GET_SECUREBITS)==0&&prctl(PR_GET_KEEPCAPS)==0);
    gid_t group[]={30013,30012};CHECK(setgroups(2,group)==0);
    CHECK(setresgid(1301,1302,1303)==0&&ids(0,1301,1302,1303)&&groups_unchanged());
    if(native){
        errno=0;CHECK(setresuid(-1,-1,(uid_t)-101)==-1&&errno==EOPNOTSUPP&&ids(1,0,0,0));
        errno=0;CHECK(setresgid(1304,1305,(gid_t)-101)==-1&&errno==EOPNOTSUPP&&ids(0,1301,1302,1303));
    }
    CHECK(setresuid(1201,1202,1203)==0&&ids(1,1201,1202,1203));
    CHECK(getuid()==1201&&geteuid()==1202&&getgid()==1301&&getegid()==1302);
    CHECK(prctl(PR_GET_SECUREBITS)==0&&prctl(PR_GET_KEEPCAPS)==0);
    errno=0;CHECK(prctl(PR_SET_SECUREBITS,0)==-1&&errno==EPERM);
    CHECK(prctl(PR_SET_KEEPCAPS,0)==0);
    CHECK(groups_unchanged());
    errno=0;CHECK(setresuid(1202,9999,1203)==-1&&errno==EPERM&&ids(1,1201,1202,1203));
    errno=0;CHECK(setresgid(1302,1301,9999)==-1&&errno==EPERM&&ids(0,1301,1302,1303));
    CHECK(setresuid(-1,-1,-1)==0&&setresgid(-1,-1,-1)==0);
    errno=0;CHECK(setreuid(1203,-1)==-1&&errno==EPERM&&ids(1,1201,1202,1203));
    errno=0;CHECK(setregid(1303,-1)==-1&&errno==EPERM&&ids(0,1301,1302,1303));
    errno=0;CHECK(setuid(1202)==-1&&errno==EPERM&&ids(1,1201,1202,1203));
    errno=0;CHECK(setgid(1302)==-1&&errno==EPERM&&ids(0,1301,1302,1303));
    if(which==0){
        CHECK(setresuid(-1,1203,-1)==0&&ids(1,1201,1203,1203));
        CHECK(setreuid(-1,1201)==0&&ids(1,1201,1201,1203));
        CHECK(setreuid(1201,-1)==0&&ids(1,1201,1201,1201));
        errno=0;CHECK(setuid(1203)==-1&&errno==EPERM&&ids(1,1201,1201,1201));
        CHECK(setresgid(-1,1303,-1)==0&&ids(0,1301,1303,1303));
        CHECK(setregid(-1,1301)==0&&ids(0,1301,1301,1303));
        CHECK(setregid(1301,-1)==0&&ids(0,1301,1301,1301));
        errno=0;CHECK(setgid(1303)==-1&&errno==EPERM&&ids(0,1301,1301,1301));
    }else if(which==1){
        CHECK(setresuid(1203,1201,1202)==0&&ids(1,1203,1201,1202));
        CHECK(setuid(1202)==0&&ids(1,1203,1202,1202));
        CHECK(setresgid(1303,1301,1302)==0&&ids(0,1303,1301,1302));
        CHECK(setgid(1302)==0&&ids(0,1303,1302,1302));
    }else{
        char *args[]={(char *)program,"--exec-check",NULL};
        char *environment[]={"LD_LIBRARY_PATH=/no-such-identity-library","LD_PRELOAD=/no-such-identity-preload.so",NULL};
        execve(program,args,environment);CHECK(0);
    }
    CHECK(groups_unchanged());return 0;
}
static int waited(pid_t p)
{int status=0;return waitpid(p,&status,0)==p&&WIFEXITED(status)&&WEXITSTATUS(status)==0;}
static int sleep_contract(int native)
{
 struct timespec start,end,request={0,20000000},left={0,0};
 CHECK(clock_gettime(CLOCK_MONOTONIC,&start)==0&&nanosleep(&request,&left)==0);
 CHECK(clock_gettime(CLOCK_MONOTONIC,&end)==0&&ns(end)-ns(start)>=ns(request));
 struct timespec tiny={0,1};CHECK(nanosleep(&tiny,NULL)==0);
 start=end;CHECK(clock_nanosleep(CLOCK_REALTIME,0,&request,NULL)==0);
 CHECK(clock_gettime(CLOCK_MONOTONIC,&end)==0&&ns(end)-ns(start)>=ns(request));
 struct timespec deadline=end;deadline.tv_nsec+=20000000;
 if(deadline.tv_nsec>=1000000000){deadline.tv_sec++;deadline.tv_nsec-=1000000000;}
 CHECK(clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&deadline,NULL)==0);
 CHECK(clock_gettime(CLOCK_MONOTONIC,&end)==0&&ns(end)>=ns(deadline));
 CHECK(clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&start,NULL)==0);
 struct timespec invalid={-1,0};errno=0;CHECK(nanosleep(&invalid,NULL)==-1&&errno==EINVAL);
 CHECK(syscall(SYS_clock_nanosleep,CLOCK_MONOTONIC,0,NULL,NULL)==-1&&errno==EFAULT);
 if(native){CHECK(clock_nanosleep(CLOCK_REALTIME,TIMER_ABSTIME,&deadline,NULL)==EOPNOTSUPP);}
 struct sigaction action={.sa_handler=interrupt_sleep,.sa_flags=SA_RESTART};sigemptyset(&action.sa_mask);
 CHECK(sigaction(SIGUSR1,&action,NULL)==0);
 for(int absolute=0;absolute<2;absolute++){
  int ready[2];CHECK(pipe(ready)==0);pid_t parent=getpid(),child=fork();CHECK(child>=0);
  if(!child){char byte;close(ready[1]);if(read(ready[0],&byte,1)!=1||nanosleep(&request,NULL)||kill(parent,SIGUSR1))_exit(208);_exit(0);}
  CHECK(close(ready[0])==0&&write(ready[1],"R",1)==1&&close(ready[1])==0);
  CHECK(clock_gettime(CLOCK_MONOTONIC,&start)==0);struct timespec target={1,0};left=(struct timespec){123,456};
  if(absolute){target=start;target.tv_sec++;CHECK(clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&target,&left)==EINTR);CHECK(left.tv_sec==123&&left.tv_nsec==456);}
  else{errno=0;CHECK(nanosleep(&target,&left)==-1&&errno==EINTR&&ns(left)>0&&ns(left)<1000000000LL);}
  CHECK(interrupted==absolute+1&&waited(child));
 }
 puts("LINUX_SERVICE_SLEEP_INTERRUPTION_PASS");return 0;
}
static void *thread_priority(void *unused)
{
 (void)unused;
 const unsigned inherited=3U<<13|4U, own=2U<<13|4U;
 long tid=syscall(SYS_gettid);
 if(syscall(SYS_ioprio_get,1,tid)!=(long)inherited||
     syscall(SYS_ioprio_set,1,tid,own)||syscall(SYS_ioprio_get,1,tid)!=(long)own)
     return (void *)(uintptr_t)1;
 return NULL;
}
static int priority_child(const char *program)
{
 const unsigned idle=3U<<13|4U;
 const unsigned priorities[]={2U<<13|7U,3U<<13,2U<<13|4U,0U,idle};
 for(unsigned i=0;i<sizeof(priorities)/sizeof(priorities[0]);i++){
  CHECK(syscall(SYS_ioprio_set,1,0,priorities[i])==0);
  CHECK(syscall(SYS_ioprio_get,1,0)==(long)priorities[i]);
 }
 pthread_t thread;void *result;
 CHECK(pthread_create(&thread,NULL,thread_priority,NULL)==0&&pthread_join(thread,&result)==0&&result==NULL);
 CHECK(syscall(SYS_ioprio_get,1,0)==(long)idle);
 pid_t child=fork();CHECK(child>=0);
 if(!child){
  if(syscall(SYS_ioprio_get,1,0)!=(long)idle)_exit(209);
  char *args[]={(char *)program,"--ioprio-exec",NULL};
  execv(program,args);_exit(210);
 }
 CHECK(waited(child)&&syscall(SYS_ioprio_get,1,0)==(long)idle);
 errno=0;CHECK(syscall(SYS_ioprio_get,0,0)==-1&&errno==EINVAL);
 CHECK(setpriority(PRIO_PROCESS,0,5)==0&&getpriority(PRIO_PROCESS,0)==5);
 CHECK(syscall(SYS_getpriority,PRIO_PROCESS,0)==15);
 CHECK(setgid(1302)==0&&setuid(1202)==0);
 CHECK(setpriority(PRIO_PROCESS,0,10)==0&&getpriority(PRIO_PROCESS,0)==10);
 errno=0;CHECK(setpriority(PRIO_PROCESS,0,5)==-1&&errno==EACCES&&getpriority(PRIO_PROCESS,0)==10);
 errno=0;CHECK(getpriority(3,0)==-1&&errno==EINVAL);
 return 0;
}
struct identity_spawn {int which,native,error;const char *program;};
static int identity_spawn_child(void *opaque)
{
    struct identity_spawn *s=opaque;s->error=child_case(s->which,s->native,s->program);
    syscall(SYS_exit,s->error);return 205;
}
static int capless_exec_contract(void)
{
    struct __user_cap_header_struct header={.version=_LINUX_CAPABILITY_VERSION_3};
    struct __user_cap_data_struct empty[2]={0},words[2]={0};
    CHECK(ids(1,0,0,0)&&prctl(PR_GET_NO_NEW_PRIVS,0,0,0,0)==1);
    CHECK(syscall(SYS_capget,&header,words)==0&&!memcmp(words,empty,sizeof(words)));
    CHECK(prctl(PR_CAPBSET_READ,CAP_CHOWN,0,0,0)==0);
    errno=0;CHECK(prctl(PR_CAPBSET_DROP,CAP_CHOWN,0,0,0)==-1&&errno==EPERM);
    errno=0;CHECK(setresuid(12345,12345,12345)==-1&&errno==EPERM);
    char path[]="/tmp/identity-capless-XXXXXX";
    int fd=mkstemp(path);
    CHECK(fd>=0&&write(fd,"X",1)==1);
    errno=0;CHECK(fchown(fd,12345,(gid_t)-1)==-1&&errno==EPERM);
    CHECK(close(fd)==0&&unlink(path)==0);
    puts("IDENTITY_EMPTY_BOUND_EXEC_PASS");
    return 0;
}

static int without_setpcap_exec_contract(void)
{
    struct __user_cap_header_struct header={.version=_LINUX_CAPABILITY_VERSION_3};
    struct __user_cap_data_struct words[2]={0};
    CHECK(ids(1,0,0,0)&&syscall(SYS_capget,&header,words)==0);
    CHECK((words[0].effective&(1U<<CAP_CHOWN))&&!(words[0].effective&(1U<<CAP_SETPCAP)));
    CHECK(!(words[0].permitted&(1U<<CAP_SETPCAP)));
    CHECK(prctl(PR_CAPBSET_READ,CAP_CHOWN,0,0,0)==1&&prctl(PR_CAPBSET_READ,CAP_SETPCAP,0,0,0)==0);
    errno=0;CHECK(prctl(PR_CAPBSET_DROP,CAP_CHOWN,0,0,0)==-1&&errno==EPERM);
    char path[]="/tmp/identity-no-setpcap-XXXXXX";
    int fd=mkstemp(path);
    CHECK(fd>=0&&fchown(fd,12345,(gid_t)-1)==0&&close(fd)==0&&unlink(path)==0);
    puts("IDENTITY_NO_SETPCAP_EXEC_PASS");
    return 0;
}

static int chown_only_exec_contract(void)
{
    struct __user_cap_header_struct header={.version=_LINUX_CAPABILITY_VERSION_3};
    const struct __user_cap_data_struct expected[2]={
        {.effective=1U<<CAP_CHOWN,.permitted=1U<<CAP_CHOWN},
    };
    struct __user_cap_data_struct words[2]={0};
    CHECK(ids(1,0,0,0)&&syscall(SYS_capget,&header,words)==0);
    CHECK(!memcmp(words,expected,sizeof(words)));
    CHECK(prctl(PR_CAPBSET_READ,CAP_CHOWN,0,0,0)==1);
    errno=0;CHECK(prctl(PR_CAPBSET_DROP,CAP_CHOWN,0,0,0)==-1&&errno==EPERM);
    errno=0;CHECK(setresuid(12345,12345,12345)==-1&&errno==EPERM);
    errno=0;CHECK(setresgid(12345,12345,12345)==-1&&errno==EPERM);
    char directory[]="/tmp/identity-chown-XXXXXX";
    CHECK(mkdtemp(directory)!=NULL);
    char path[sizeof(directory)+5];
    snprintf(path,sizeof(path),"%s/file",directory);
    int fd=open(path,O_CREAT|O_EXCL|O_RDWR,0600);
    struct stat attributes;
    CHECK(fd>=0&&fchown(fd,12345,12345)==0&&fstat(fd,&attributes)==0);
    CHECK(attributes.st_uid==12345&&attributes.st_gid==12345&&close(fd)==0);
    errno=0;CHECK(open(path,O_RDONLY)==-1&&errno==EACCES);
    int executable=open("/usr/bin/true",O_PATH|O_CLOEXEC);
    CHECK(executable>=0&&faccessat(executable,"",X_OK,AT_EMPTY_PATH)==0&&close(executable)==0);
    int protected=open(path,O_PATH|O_CLOEXEC);
    CHECK(protected>=0);
    errno=0;CHECK(faccessat(protected,"",R_OK,AT_EMPTY_PATH)==-1&&errno==EACCES);
    CHECK(close(protected)==0&&unlink(path)==0&&rmdir(directory)==0);
    puts("IDENTITY_CHOWN_ONLY_EXEC_PASS");
    return 0;
}

static int bounding_contract(const char *program,uint64_t retained,const char *mode)
{
    CHECK(prctl(PR_CAPBSET_READ,CAP_CHOWN,0,0,0)==1);
    pid_t child=fork();
    CHECK(child>=0);
    if(!child){
        struct __user_cap_header_struct header={.version=_LINUX_CAPABILITY_VERSION_3};
        struct __user_cap_data_struct before[2]={0},after[2]={0};
        CHECK(syscall(SYS_capget,&header,before)==0&&(before[0].effective&1));
        for(unsigned bit=0;bit<=40;bit++){
            if(retained&(1ULL<<bit))continue;
            CHECK(prctl(PR_CAPBSET_DROP,bit,0,0,0)==0);
            CHECK(prctl(PR_CAPBSET_READ,bit,0,0,0)==0);
        }
        CHECK(syscall(SYS_capget,&header,after)==0&&!memcmp(before,after,sizeof(after)));
        CHECK(syscall(SYS_capset,&header,after)==0);
        CHECK(prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)==0);
        execl(program,program,mode,(char *)NULL);
        CHECK(0);
    }
    CHECK(waited(child));
    CHECK(prctl(PR_CAPBSET_READ,CAP_CHOWN,0,0,0)==1&&ids(1,0,0,0));
    return 0;
}

int main(int argc,char **argv)
{
    if(argc==2&&!strcmp(argv[1],"--ioprio-exec")){
        CHECK(syscall(SYS_ioprio_get,1,0)==(3<<13|4));return 0;
    }
    if(argc==2&&!strcmp(argv[1],"--capless-exec"))return capless_exec_contract();
    if(argc==2&&!strcmp(argv[1],"--no-setpcap-exec"))return without_setpcap_exec_contract();
    if(argc==2&&!strcmp(argv[1],"--chown-only-exec"))return chown_only_exec_contract();
    if(argc==2&&!strcmp(argv[1],"--exec-check")){
        CHECK(ids(1,1201,1202,1202)&&ids(0,1301,1302,1302)&&groups_unchanged());
        CHECK(prctl(PR_GET_SECUREBITS)==0&&prctl(PR_GET_KEEPCAPS)==0);
        CHECK(getauxval(AT_SECURE)==1&&!getenv("LD_LIBRARY_PATH")&&!getenv("LD_PRELOAD"));return 0;
    }
    if(argc==2&&!strcmp(argv[1],"--inert-exec-check")){
        uid_t ruid,euid,suid;gid_t rgid,egid,sgid;
        CHECK(getresuid(&ruid,&euid,&suid)==0&&getresgid(&rgid,&egid,&sgid)==0);
        printf("IDENTITY_INERT_EXEC uid=%u:%u:%u gid=%u:%u:%u secure=%lu\n",ruid,euid,suid,rgid,egid,sgid,getauxval(AT_SECURE));
        CHECK(geteuid()==0&&getegid()==0&&getauxval(AT_SECURE)==0);return 0;
    }
    int native=0,vfork_check=0;
    for(int i=1;i<argc;i++){if(!strcmp(argv[i],"--native"))native=1;else if(!strcmp(argv[i],"--vfork"))vfork_check=1;else CHECK(0);}
    CHECK(prctl(PR_GET_SECUREBITS,0,0,0,0)==0&&prctl(PR_GET_KEEPCAPS,0,0,0,0)==0);
    CHECK(prctl(PR_SET_SECUREBITS,0,0,0,0)==0&&prctl(PR_SET_KEEPCAPS,0,0,0,0)==0);
    CHECK(geteuid()==0);errno=0;CHECK(setuid((uid_t)-1)==-1&&errno==EINVAL&&ids(1,0,0,0));
    CHECK(atexit(cleanup_files)==0);
    CHECK(bounding_contract(argv[0],0,"--capless-exec")==0);
    CHECK(bounding_contract(argv[0],~(1ULL<<CAP_SETPCAP),"--no-setpcap-exec")==0);
    CHECK(bounding_contract(argv[0],1ULL<<CAP_CHOWN,"--chown-only-exec")==0);
    CHECK(sleep_contract(native)==0);
    CHECK(prctl(PR_GET_SECUREBITS)==0&&prctl(PR_SET_SECUREBITS,0)==0);
    CHECK(prctl(PR_GET_KEEPCAPS)==0&&prctl(PR_SET_KEEPCAPS,0)==0);
    if(native){
        errno=0;CHECK(prctl(PR_SET_SECUREBITS,1)==-1&&errno==EOPNOTSUPP&&prctl(PR_GET_SECUREBITS)==0);
    }
    CHECK(prctl(PR_SET_KEEPCAPS,1)==0&&prctl(PR_GET_KEEPCAPS)==1&&prctl(PR_GET_SECUREBITS)==16);
    CHECK(prctl(PR_SET_KEEPCAPS,0)==0&&prctl(PR_GET_KEEPCAPS)==0);
    errno=0;CHECK(setgid((gid_t)-1)==-1&&errno==EINVAL);
    int nice=getpriority(PRIO_PROCESS,0);pid_t priority=fork();CHECK(priority>=0);
    if(!priority)_exit(priority_child(argv[0]));
    CHECK(waited(priority)&&getpriority(PRIO_PROCESS,0)==nice);
    char *executable=executable_path;
    int source=open(argv[0],O_RDONLY),copy=mkstemp(executable);CHECK(source>=0&&copy>=0);
    struct statfs filesystem;CHECK(fstatfs(copy,&filesystem)==0&&!(filesystem.f_flags&MS_NOSUID));
    char block[4096];ssize_t got;
    while((got=read(source,block,sizeof(block)))>0)CHECK(write(copy,block,(size_t)got)==got);
    CHECK(got==0&&close(source)==0&&close(copy)==0&&chown(executable,0,0)==0&&chmod(executable,06755)==0);
    pid_t inert=fork();CHECK(inert>=0);
    if(!inert){char *args[]={executable,"--inert-exec-check",NULL};execv(executable,args);_exit(205);}
    CHECK(waited(inert));
    if(native){
        inert=fork();CHECK(inert>=0);
        if(!inert){
            if(setgid(1302)||setuid(1202))_exit(206);
            char *args[]={executable,"--inert-exec-check",NULL};errno=0;execv(executable,args);
            _exit(errno==EACCES&&geteuid()==1202&&getegid()==1302?0:207);
        }
        CHECK(waited(inert));
    }
    CHECK(unlink(executable)==0);
    for(int i=0;i<3;i++){
        pid_t child=fork();CHECK(child>=0);if(!child)_exit(child_case(i,native,argv[0]));
        CHECK(waited(child));CHECK(ids(1,0,0,0));
    }
    /* Supplementary membership remains authoritative when primary gid moves.
     * A fresh native open tests enforcement, beyond getgroups/stat output. */
    char *path=group_path;
    int fd=mkstemp(path);CHECK(fd>=0&&close(fd)==0);
    CHECK(chown(path,0,30012)==0&&chmod(path,0040)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        gid_t group=30012;if(setgroups(1,&group)||setgid(1302)||setuid(1202))_exit(202);
        fd=open(path,O_RDONLY);if(fd<0||close(fd))_exit(203);
        if(setgid(1302)||getgroups(1,&group)!=1||group!=30012)_exit(204);
        _exit(0);
    }
    CHECK(waited(child)&&unlink(path)==0);
    if(vfork_check){
        gid_t original[16]={},after[16]={};int count=getgroups(16,original);CHECK(count>=0);
        gid_t r,e,s;CHECK(getresgid(&r,&e,&s)==0);
        for(int execute=0;execute<2;execute++){
            struct identity_spawn spawn={.which=execute?2:0,.native=native,.program=argv[0],.error=-1};
            long pid=rd_clone_vfork(0x4111,child_stack+sizeof(child_stack),identity_spawn_child,&spawn);
            CHECK(pid>0&&waited(pid));CHECK(execute||spawn.error==0);
            CHECK(ids(1,0,0,0)&&ids(0,r,e,s));
            CHECK(getgroups(16,after)==count&&!memcmp(original,after,count*sizeof(gid_t)));
        }
        puts("LINUX_IDENTITY_VFORK_INDEPENDENCE_PASS");
    }
    puts("LINUX_IDENTITY_TRANSITIONS_PASS");return 0;
}
