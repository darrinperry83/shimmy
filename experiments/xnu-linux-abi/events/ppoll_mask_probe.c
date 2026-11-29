#define _GNU_SOURCE
#include <sys/syscall.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <poll.h>
#include <signal.h>
#include <ucontext.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"PPOLL_MASK_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
static volatile sig_atomic_t seen,bad,second;
static uint64_t expected;
static int setmask(const uint64_t *mask,uint64_t *old){return syscall(SYS_rt_sigprocmask,SIG_SETMASK,mask,old,8);}
static int restored(void){uint64_t current=0;return !setmask(NULL,&current)&&current==expected;}
static void handler(int sig,siginfo_t *info,void *context){
 (void)info;uint64_t saved=0;ucontext_t *u=context;memcpy(&saved,&u->uc_sigmask,8);
 if(saved!=expected)bad=1;
 if(sig==SIGUSR1)seen++;else if(sig==SIGUSR2)second++;else bad=1;
}
static long waitmask(struct pollfd *p,unsigned count,struct timespec *timeout,const uint64_t *mask){return syscall(SYS_ppoll,p,count,timeout,mask,8);}
int main(void){
 struct sigaction a={.sa_sigaction=handler,.sa_flags=SA_SIGINFO|SA_RESTART};sigemptyset(&a.sa_mask);
 CHECK(sigaction(SIGUSR1,&a,NULL)==0&&sigaction(SIGUSR2,&a,NULL)==0);
 uint64_t initial=0;expected=(1ULL<<(SIGUSR1-1))|(1ULL<<63);CHECK(setmask(&expected,&initial)==0);
 uint64_t unblocked=expected&~(1ULL<<(SIGUSR1-1));
 /* A pre-existing blocked signal must interrupt atomically, even though its
  * handler uses SA_RESTART; the frame and return must carry the old mask. */
 for(int i=0;i<100;i++){
  CHECK(kill(getpid(),SIGUSR1)==0);struct timespec timeout={1,0};errno=0;
  CHECK(waitmask(NULL,0,&timeout,&unblocked)==-1&&errno==EINTR);
  CHECK(seen==i+1&&!bad&&restored()&&timeout.tv_sec==0&&timeout.tv_nsec>0);
 }
 int fd=eventfd(1,EFD_NONBLOCK);CHECK(fd>=0);struct pollfd poll={.fd=fd,.events=POLLIN};
 uint64_t temporary=expected|(1ULL<<(SIGUSR2-1));struct timespec zero={0,0};
 int file=open("/usr/bin/bash",O_RDONLY|O_CLOEXEC);
 CHECK(file>=0);
 int closed=dup(file);
 CHECK(closed>=0&&close(closed)==0);
 struct pollfd status_only[]={{.fd=file},{.fd=closed},{.fd=-1,.revents=POLLIN}};
 CHECK(waitmask(status_only,3,&zero,NULL)==1);
 CHECK(status_only[0].revents==0&&status_only[1].revents==POLLNVAL&&status_only[2].revents==0);
 CHECK(close(file)==0);
 CHECK(kill(getpid(),SIGUSR1)==0);
 struct timespec readywait={1,0};
 CHECK(waitmask(&poll,1,&readywait,&unblocked)==1&&seen==100&&restored());
 /* Ready descriptors win over the pending signal. With no ready descriptor,
  * the pending signal interrupts even an immediate zero-timeout wait. */
 errno=0;CHECK(waitmask(NULL,0,&zero,&unblocked)==-1&&errno==EINTR&&seen==101&&restored());
 CHECK(waitmask(&poll,1,&zero,&temporary)==1&&(poll.revents&POLLIN)&&restored());
 uint64_t value=0;CHECK(read(fd,&value,8)==8&&value==1);
 struct timespec shortwait={0,2000000};CHECK(waitmask(&poll,1,&shortwait,&temporary)==0&&restored());
 errno=0;CHECK(waitmask((void *)1,1,&zero,&temporary)==-1&&errno==EFAULT&&restored());
 struct timespec invalid={0,1000000000};errno=0;
 CHECK(waitmask(NULL,0,&invalid,&temporary)==-1&&errno==EINVAL&&restored());
 errno=0;CHECK(syscall(SYS_ppoll,NULL,0,&zero,&temporary,4)==-1&&errno==EINVAL&&restored());
 errno=0;CHECK(waitmask(NULL,0,&zero,(void *)1)==-1&&errno==EFAULT&&restored());
 pid_t child=fork();CHECK(child>=0);
 if(!child){usleep(10000);if(kill(getppid(),SIGUSR2))_exit(202);_exit(0);}
 shortwait=(struct timespec){0,50000000};
 CHECK(waitmask(&poll,1,&shortwait,&temporary)==0&&restored()&&second==1&&!bad);
 int status;CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 CHECK(close(fd)==0&&setmask(&initial,NULL)==0);
 puts("LINUX_PPOLL_MASK_PASS");return 0;
}
