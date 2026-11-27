#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"FDCLEANUP_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
static int range(unsigned first,unsigned last,unsigned flags){return syscall(SYS_close_range,first,last,flags);}
static int closed(int fd){errno=0;return fcntl(fd,F_GETFD)==-1&&errno==EBADF;}
static int high(int fd,int value){return fcntl(fd,F_DUPFD,value);}
static int waited(pid_t child){int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);return got==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0;}
int main(int argc,char **argv){
 if(argc==2&&!strcmp(argv[1],"exec-check")){
  CHECK(fcntl(100,F_GETFD)==0&&closed(101)&&closed(102)&&fcntl(103,F_GETFD)==0);
  return 0;
 }
 CHECK(argc==1);
 errno=0;CHECK(range(10,9,0)==-1&&errno==EINVAL);
 errno=0;CHECK(range(10,20,1)==-1&&errno==EINVAL);
 CHECK(range(UINT_MAX,UINT_MAX,0)==0&&range(UINT_MAX,UINT_MAX,6)==0);
 int pipefd[2];CHECK(pipe2(pipefd,O_CLOEXEC)==0);
 for(int fd=100;fd<=103;fd++)CHECK(high(pipefd[0],fd)==fd);
 CHECK(close(101)==0&&range(100,102,0)==0&&closed(100)&&closed(101)&&closed(102)&&fcntl(103,F_GETFD)==0);
 CHECK(close(103)==0);
 for(int fd=100;fd<=103;fd++)CHECK(high(pipefd[0],fd)==fd);
 CHECK(range(101,101,4)==0&&fcntl(101,F_GETFD)==FD_CLOEXEC&&fcntl(102,F_GETFD)==0);
 CHECK(range(101,102,6)==0&&fcntl(100,F_GETFD)==0&&fcntl(101,F_GETFD)==FD_CLOEXEC&&fcntl(102,F_GETFD)==FD_CLOEXEC&&fcntl(103,F_GETFD)==0);
 pid_t child=fork();CHECK(child>=0);
 if(!child){char *args[]={argv[0],"exec-check",NULL};execv(argv[0],args);_exit(202);}
 CHECK(waited(child)&&fcntl(101,F_GETFD)==FD_CLOEXEC);
 child=fork();CHECK(child>=0);
 if(!child){if(range(100,UINT_MAX,2)||!closed(100)||!closed(101)||!closed(102)||!closed(103))_exit(203);_exit(0);}
 CHECK(waited(child)&&fcntl(100,F_GETFD)==0&&fcntl(103,F_GETFD)==0&&range(100,UINT_MAX,0)==0);
 CHECK(close(pipefd[0])==0&&close(pipefd[1])==0);
 int efd=eventfd(0,0),ep=epoll_create1(EPOLL_CLOEXEC),pfd=syscall(SYS_pidfd_open,getpid(),0);
 CHECK(efd>=0&&ep>=0&&pfd>=0);
 CHECK(high(efd,130)==130&&high(ep,131)==131&&high(pfd,132)==132);
 CHECK(close(efd)==0&&close(ep)==0&&close(pfd)==0&&range(130,UINT_MAX,0)==0&&closed(130)&&closed(131)&&closed(132));
 efd=eventfd(0,0);ep=epoll_create1(0);CHECK(efd>=0&&ep>=0);
 struct epoll_event event={.events=EPOLLIN,.data.u64=42};CHECK(epoll_ctl(ep,EPOLL_CTL_ADD,efd,&event)==0);
 CHECK(range(efd,efd,0)==0);
 int replacement=eventfd(1,0);CHECK(replacement==efd&&epoll_wait(ep,&event,1,0)==0);
 CHECK(close(replacement)==0&&close(ep)==0);
 static char written[65536],readback[65536];for(unsigned i=0;i<sizeof(written);i++)written[i]=(char)(i*17);
 char path[128];CHECK(snprintf(path,sizeof(path),"/tmp/rdxnu-sync-%ld",(long)getpid())>0);
 int fd=open(path,O_CREAT|O_EXCL|O_RDWR,0600);CHECK(fd>=0);
 CHECK(write(fd,written,sizeof(written))==sizeof(written)&&syscall(SYS_sync)==0&&close(fd)==0);
 fd=open(path,O_RDONLY);CHECK(fd>=0&&read(fd,readback,sizeof(readback))==sizeof(readback)&&!memcmp(written,readback,sizeof(written))&&close(fd)==0&&unlink(path)==0);
 puts("LINUX_FDCLEANUP_SYNC_PASS");return 0;
}
