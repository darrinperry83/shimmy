#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"SERVICE_SETUP_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
static int waited(pid_t child){int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);return got==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0;}
extern long rd_clone_vfork(unsigned long,void *,void (*)(void *),void *);
static unsigned char child_stack[65536] __attribute__((aligned(16)));
struct child_limit {struct rlimit limit;volatile int error;const char *program;int execute;};
static void limit_child(void *arg){
 struct child_limit *s=arg;struct rlimit got={};
 if(syscall(SYS_prlimit64,0,RLIMIT_MEMLOCK,&s->limit,NULL)||syscall(SYS_prlimit64,0,RLIMIT_MEMLOCK,NULL,&got)||got.rlim_cur!=8192)s->error=1;
 if(s->execute&&!s->error){char *args[]={(char *)s->program,"--borrowed-exec-check",NULL};execv(args[0],args);s->error=2;}
 syscall(SYS_exit,s->error?204:0);__builtin_unreachable();
}
int main(int argc,char **argv){
 gid_t groups[16]={};struct rlimit before,limit,got;int native_check=0,vfork_check=0;
 if(argc==2&&!strcmp(argv[1],"--borrowed-exec-check")){
  CHECK(getrlimit(RLIMIT_MEMLOCK,&got)==0&&got.rlim_cur==8192);return 0;
 }
 if(argc==2&&!strcmp(argv[1],"--child-check")){
  CHECK(getgroups(16,groups)==1&&groups[0]==30014);
  CHECK(getrlimit(RLIMIT_MEMLOCK,&got)==0&&got.rlim_cur==16384);return 0;
 }
 if(argc==2&&!strcmp(argv[1],"--limit-check")){
  CHECK(getrlimit(RLIMIT_MEMLOCK,&got)==0&&got.rlim_cur==16384);return 0;
 }
 if(argc==2&&!strcmp(argv[1],"--empty-check")){CHECK(getgroups(0,NULL)==0);return 0;}
 for(int i=1;i<argc;i++){if(!strcmp(argv[i],"--native"))native_check=1;else if(!strcmp(argv[i],"--vfork"))vfork_check=1;else CHECK(0);}
 CHECK(getrlimit(RLIMIT_MEMLOCK,&before)==0&&before.rlim_max>=65536);
 limit=(struct rlimit){16384,before.rlim_max};
 CHECK(prlimit(0,RLIMIT_MEMLOCK,&limit,&got)==0&&got.rlim_cur==before.rlim_cur&&got.rlim_max==before.rlim_max);
 CHECK(getrlimit(RLIMIT_MEMLOCK,&got)==0&&got.rlim_cur==16384&&got.rlim_max==before.rlim_max);
 struct rlimit invalid={32768,16384};errno=0;CHECK(setrlimit(RLIMIT_MEMLOCK,&invalid)==-1&&errno==EINVAL);
 errno=0;CHECK(syscall(SYS_prlimit64,0,RLIMIT_MEMLOCK,(void *)1,NULL)==-1&&errno==EFAULT);
 if(geteuid()){
  struct rlimit raised={16384,before.rlim_max+1};errno=0;CHECK(setrlimit(RLIMIT_MEMLOCK,&raised)==-1&&errno==EPERM);
 }
 errno=0;CHECK(syscall(SYS_getgroups,-1,groups)==-1&&errno==EINVAL);
 int count=getgroups(0,NULL);CHECK(count>=0&&count<=16);
 CHECK(getgroups(16,groups)==count);
 if(geteuid()){
  errno=0;CHECK(setgroups(0,NULL)==-1&&errno==EPERM);
  CHECK(getgroups(0,NULL)==count);
 }else{
  CHECK(setgroups(0,NULL)==0&&getgroups(0,(void *)1)==0);
  gid_t input[]={30013,30012,30012};gid_t effective=getegid();
  CHECK(setgroups(3,input)==0&&getegid()==effective&&getgroups(16,groups)==3&&groups[0]==30012&&groups[1]==30012&&groups[2]==30013);
  errno=0;CHECK(getgroups(1,groups)==-1&&errno==EINVAL);
  errno=0;CHECK(syscall(SYS_getgroups,3,(void *)1)==-1&&errno==EFAULT);
  errno=0;CHECK(setgroups(1,(void *)1)==-1&&errno==EFAULT);
  gid_t bad=(gid_t)-1;errno=0;CHECK(setgroups(1,&bad)==-1&&errno==EINVAL);
  gid_t reserved=(gid_t)-101;
  if(native_check){errno=0;CHECK(setgroups(1,&reserved)==-1&&errno==EOPNOTSUPP);}
  else {CHECK(setgroups(1,&reserved)==0);CHECK(setgroups(3,input)==0);}
  gid_t maximum[16];for(unsigned i=0;i<16;i++)maximum[i]=30100+i;
  CHECK(setgroups(15,maximum)==0&&getgroups(16,groups)==15&&!memcmp(groups,maximum,15*sizeof(gid_t)));
  if(native_check){errno=0;CHECK(setgroups(16,maximum)==-1&&errno==EOPNOTSUPP&&getgroups(0,NULL)==15);}
  else CHECK(setgroups(16,maximum)==0);
  CHECK(setgroups(3,input)==0);
  CHECK(getgroups(0,NULL)==3);
 }
 if(native_check){char ack=0;CHECK(write(198,"R",1)==1&&read(199,&ack,1)==1&&ack=='Y'&&close(198)==0&&close(199)==0);}
 pid_t child=fork();CHECK(child>=0);
 if(!child){
  if(!geteuid()){gid_t group=30014;if(setgroups(1,&group))_exit(202);}
  char *args[]={argv[0],geteuid()?"--limit-check":"--child-check",NULL};execv(args[0],args);_exit(203);
 }
 CHECK(waited(child));
 if(!geteuid()){
  child=fork();CHECK(child>=0);
  if(!child){if(setgroups(0,NULL))_exit(205);char *args[]={argv[0],"--empty-check",NULL};execv(argv[0],args);_exit(206);}
  CHECK(waited(child));
 }
 if(vfork_check){
  for(int execute=0;execute<2;execute++){
   struct child_limit s={.limit={8192,before.rlim_max},.program=argv[0],.execute=execute};
   long pid=rd_clone_vfork(0x4111,child_stack+sizeof(child_stack),limit_child,&s);
   CHECK(pid>0&&s.error==0&&waited(pid));
   CHECK(getrlimit(RLIMIT_MEMLOCK,&got)==0&&got.rlim_cur==16384);
  }
  puts("LINUX_SERVICE_VFORK_LIMITS_PASS");
 }
 if(!geteuid())CHECK(getgroups(16,groups)==3&&groups[0]==30012&&groups[1]==30012&&groups[2]==30013);
 CHECK(setrlimit(RLIMIT_MEMLOCK,&before)==0);
 puts("LINUX_SERVICE_SETUP_PASS");return 0;
}
