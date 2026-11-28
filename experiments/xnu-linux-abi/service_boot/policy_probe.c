#define _GNU_SOURCE
#include <linux/capability.h>
#include <sys/syscall.h>
#include <sys/prctl.h>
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
static void broker_credential_transition(void)
{
 struct __user_cap_header_struct header={.version=_LINUX_CAPABILITY_VERSION_3};
 struct __user_cap_data_struct before[2]={0},after[2]={0};
 const unsigned transition=(1U<<CAP_SETUID)|(1U<<CAP_SETGID);
 struct __user_cap_data_struct working[2]={{.effective=transition,.permitted=transition}};
 struct __user_cap_data_struct empty[2]={0};
 CHECK(syscall(SYS_capget,&header,before)==0);
 CHECK((before[0].effective&transition)==transition);
 char path[]="/tmp/rdxnu-broker-credential-XXXXXX";
 int fd=mkstemp(path);
 CHECK(fd>=0&&unlink(path)==0);
 pid_t child=fork();
 CHECK(child>=0);
 if(!child){
  CHECK(prctl(PR_SET_KEEPCAPS,1,0,0,0)==0);
  CHECK(syscall(SYS_capset,&header,working)==0);
  CHECK(syscall(SYS_capget,&header,after)==0&&!memcmp(after,working,sizeof(after)));
  CHECK(geteuid()==0);
  errno=0;
  CHECK(fchown(fd,12345,(gid_t)-1)==-1&&errno==EPERM);
  CHECK(setresgid(81,81,81)==0&&setgroups(0,NULL)==0&&setresuid(81,81,81)==0);
  uid_t ruid,euid,suid;
  gid_t rgid,egid,sgid;
  CHECK(getresuid(&ruid,&euid,&suid)==0&&ruid==81&&euid==81&&suid==81);
  CHECK(getresgid(&rgid,&egid,&sgid)==0&&rgid==81&&egid==81&&sgid==81&&getgroups(0,NULL)==0);
  CHECK(syscall(SYS_capget,&header,after)==0);
  CHECK(!after[0].effective&&after[0].permitted==transition&&!after[0].inheritable);
  CHECK(prctl(PR_SET_KEEPCAPS,0,0,0,0)==0&&syscall(SYS_capset,&header,empty)==0);
  CHECK(syscall(SYS_capget,&header,after)==0&&!memcmp(after,empty,sizeof(after)));
  errno=0;
  CHECK(syscall(SYS_capset,&header,working)==-1&&errno==EPERM);
  errno=0;
  CHECK(setresuid(0,0,0)==-1&&errno==EPERM);
  _exit(0);
 }
 int status=0;
 CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 CHECK(syscall(SYS_capget,&header,after)==0&&!memcmp(after,before,sizeof(after)));
 CHECK(fchown(fd,12345,(gid_t)-1)==0&&close(fd)==0);
 puts("LINUX_BROKER_CREDENTIAL_TRANSITION_CONTRACT_PASS");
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
int main(void){setvbuf(stdout,NULL,_IONBF,0);CHECK(geteuid()==0);capabilities();broker_credential_transition();oom_policy();return 0;}
