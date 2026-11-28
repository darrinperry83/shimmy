#define _GNU_SOURCE
#include <linux/capability.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <grp.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"SERVICE_POLICY_CHECK line=%d %s errno=%d\n",__LINE__,#x,errno);exit(1);}}while(0)
static void capabilities(void){
 struct __user_cap_header_struct header={0};
 CHECK(syscall(SYS_capget,&header,NULL)==0&&header.version==_LINUX_CAPABILITY_VERSION_3);
 struct __user_cap_data_struct before[2]={0},after[2]={0};CHECK(syscall(SYS_capget,&header,before)==0);
 CHECK((before[0].effective&1)&&(before[0].permitted&1));
 char path[]="/tmp/rdxnu-capability-XXXXXX";int fd=mkstemp(path);CHECK(fd>=0&&unlink(path)==0);
 pid_t child=fork();CHECK(child>=0);
 if(!child){
  struct __user_cap_data_struct dropped[2];memcpy(dropped,before,sizeof(dropped));dropped[0].effective&=~1U;dropped[0].permitted&=~1U;dropped[0].inheritable&=~1U;
  CHECK(syscall(SYS_capset,&header,dropped)==0&&syscall(SYS_capget,&header,after)==0&&!(after[0].effective&1)&&!(after[0].permitted&1));
  CHECK(geteuid()==0);errno=0;CHECK(fchown(fd,12345,(gid_t)-1)==-1&&errno==EPERM);
  _exit(0);
 }
 int status;CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 CHECK(syscall(SYS_capget,&header,after)==0&&after[0].effective==before[0].effective&&after[0].permitted==before[0].permitted);
 CHECK(fchown(fd,12345,(gid_t)-1)==0&&close(fd)==0);puts("LINUX_CAPABILITY_DROP_NATIVE_AUTHORITY_CONTRACT_PASS");
}
static int read_score(void){char text[32];int fd=open("/proc/self/oom_score_adj",O_RDONLY|O_CLOEXEC);CHECK(fd>=0);ssize_t n=read(fd,text,sizeof(text)-1);CHECK(n>0&&close(fd)==0);text[n]=0;return atoi(text);}
static int write_score(const char *score){int fd=open("/proc/self/oom_score_adj",O_WRONLY|O_CLOEXEC);CHECK(fd>=0);ssize_t n=write(fd,score,strlen(score));int error=errno;CHECK(close(fd)==0);errno=error;return (int)n;}
static void oom_policy(void){
 pid_t child=fork();CHECK(child>=0);
 if(!child){
  CHECK(write_score("-900")==4&&read_score()==-900);
  CHECK(write_score("0")==1&&read_score()==0);
  int held=open("/proc/self/oom_score_adj",O_RDWR|O_CLOEXEC);CHECK(held>=0);
  CHECK(setgroups(0,NULL)==0&&setgid(65534)==0&&setuid(65534)==0);
  CHECK(write(held,"250",3)==3&&read_score()==250);errno=0;CHECK(write(held,"-900",4)==-1&&errno==EACCES);CHECK(close(held)==0);
  _exit(0);
 }
 int status;CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 puts("LINUX_OOM_POLICY_VALUES_PERMISSIONS_REFERENCE_PASS");
}
int main(void){setvbuf(stdout,NULL,_IONBF,0);CHECK(geteuid()==0);capabilities();oom_policy();return 0;}
