#define _GNU_SOURCE
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <sys/epoll.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"PIDFD_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 1;}}while(0)
#ifndef F_DUPFD_QUERY
#define F_DUPFD_QUERY 1027
#endif
static int pidopen(pid_t pid,unsigned flags){return (int)syscall(SYS_pidfd_open,pid,flags);}
static int pidsignal(int fd,int sig){return (int)syscall(SYS_pidfd_send_signal,fd,sig,NULL,0);}
static int fdinfo(int fd,pid_t pid){
 char path[80],data[512],wanted[64];snprintf(path,sizeof(path),"/proc/self/fdinfo/%d",fd);
 int f=open(path,O_RDONLY);if(f<0)return 0;ssize_t n=read(f,data,sizeof(data)-1);close(f);if(n<0)return 0;data[n]=0;
 snprintf(wanted,sizeof(wanted),"Pid:\t%d\n",pid);return strstr(data,wanted)!=NULL;
}
struct pidfd_identity {
 uint64_t mask,cgroupid;
 uint32_t pid,tgid,ppid,ruid,rgid,euid,egid,suid,sgid,fsuid,fsgid;
 int32_t exit_code;
 uint32_t coredump[4];
 uint64_t supported;
};
#define PIDFD_IDENTITY _IOWR(0xff,11,struct pidfd_identity)
static int verify_identity(int fd,pid_t expected)
{
 struct pidfd_identity identity={.mask=1};
 int result=ioctl(fd,PIDFD_IDENTITY,&identity);
 if(result<0&&errno==ENOTTY){puts("LINUX_PIDFD_INFO_UNAVAILABLE");return 0;}
 CHECK(result==0);
 CHECK((identity.mask&3)==3&&identity.pid==(uint32_t)expected&&identity.tgid==(uint32_t)expected);
 CHECK(identity.ruid==getuid()&&identity.euid==geteuid()&&identity.rgid==getgid()&&identity.egid==getegid());
 CHECK(ioctl(0,PIDFD_IDENTITY,&identity)==-1&&errno==ENOTTY);
 puts("LINUX_PIDFD_INFO_PASS");
 return 0;
}
int main(int argc,char **argv){
 if(argc==2&&!strcmp(argv[1],"mount-only")){if(access("/proc/self/fdinfo",F_OK)==0)return 0;return mount("proc","/proc","proc",0,NULL)?3:0;}
 if(argc==4&&!strcmp(argv[1],"exec-child")){char token;if(fcntl(atoi(argv[3]),F_GETFD)!=-1||errno!=EBADF)return 39;return read(atoi(argv[2]),&token,1)==1&&token==42?37:38;}
 int mounted=access("/proc/self/fd",F_OK)!=0;CHECK(!mounted||mount("proc","/proc","proc",0,NULL)==0);
 CHECK(pidopen(0,0)==-1&&errno==EINVAL);CHECK(pidopen(getpid(),1)==-1&&errno==EINVAL);
 int self=pidopen(getpid(),0);CHECK(self>=0);CHECK(fcntl(self,F_GETFD)==FD_CLOEXEC);CHECK((fcntl(self,F_GETFL)&O_ACCMODE)==O_RDWR);
 CHECK(pidsignal(self,0)==0);CHECK(pidsignal(-1,0)==-1&&errno==EBADF);CHECK(pidsignal(0,0)==-1&&errno==EBADF);
 char byte;CHECK(read(self,&byte,1)==-1&&errno==EINVAL);CHECK(write(self,"x",1)==-1&&errno==EINVAL);
 struct stat st;struct statfs fs;CHECK(fstat(self,&st)==0&&st.st_ino!=0);CHECK(fstatfs(self,&fs)==0);printf("PIDFD_FS=%lx mode=%o\n",(unsigned long)fs.f_type,st.st_mode);
 int again=pidopen(getpid(),0);struct stat other;CHECK(again>=0&&fstat(again,&other)==0&&st.st_ino==other.st_ino&&st.st_dev==other.st_dev);
 int self_alias=dup(self);CHECK(self_alias>=0);
 int query=fcntl(self,F_DUPFD_QUERY,self_alias);
 if(query<0){CHECK(errno==EINVAL);puts("LINUX_F_DUPFD_QUERY_UNAVAILABLE");}
 else{
  CHECK(query==1&&fcntl(self,F_DUPFD_QUERY,again)==0);
  CHECK(fcntl(-1,F_DUPFD_QUERY,self)==-1&&errno==EBADF);
  puts("LINUX_F_DUPFD_QUERY_PASS");
 }
 close(self_alias);close(again);
 CHECK(verify_identity(self,getpid())==0);
 CHECK(fdinfo(self,getpid()));siginfo_t info={0};CHECK(waitid(P_PIDFD,self,&info,WEXITED|WNOHANG)==-1&&errno==ECHILD);
 int sync[2];CHECK(pipe(sync)==0);pid_t child=fork();CHECK(child>=0);
 if(!child){close(sync[1]);char number[24],closed[24];snprintf(number,sizeof(number),"%d",sync[0]);snprintf(closed,sizeof(closed),"%d",self);char *args[]={argv[0],"exec-child",number,closed,NULL};execv(argv[0],args);_exit(99);}
 close(sync[0]);int fd=pidopen(child,O_NONBLOCK);CHECK(fd>=0&&fcntl(fd,F_GETFL)&O_NONBLOCK);CHECK(fdinfo(fd,child));CHECK(pidsignal(fd,0)==0);
 CHECK(waitid(P_PIDFD,fd,&info,WEXITED)==-1&&errno==EAGAIN);
 memset(&info,0xff,sizeof(info));CHECK(waitid(P_PIDFD,fd,&info,WEXITED|WNOHANG)==0&&info.si_pid==0);
 int alias=dup(fd);CHECK(alias>=0);close(fd);fd=alias;
 struct pollfd poller={fd,POLLIN,0};CHECK(poll(&poller,1,0)==0);
 int ep=epoll_create1(EPOLL_CLOEXEC);struct epoll_event event={.events=EPOLLIN,.data.u64=0x123456};CHECK(ep>=0&&epoll_ctl(ep,EPOLL_CTL_ADD,fd,&event)==0);
 int store=epoll_create1(EPOLL_CLOEXEC);struct epoll_event stored={.events=0,.data.u64=0x123457};
 CHECK(store>=0&&epoll_ctl(store,EPOLL_CTL_ADD,fd,&stored)==0);
 CHECK(epoll_wait(store,&stored,1,0)==0);
 CHECK(write(sync[1],"*",1)==1);close(sync[1]);CHECK(epoll_wait(ep,&event,1,5000)==1&&event.data.u64==0x123456&&(event.events&EPOLLIN));
 CHECK(poll(&poller,1,0)==1&&(poller.revents&POLLIN));
 CHECK(waitid(P_PIDFD,fd,&info,WEXITED|WNOWAIT)==0&&info.si_pid==child&&info.si_code==CLD_EXITED&&info.si_status==37);
 CHECK(epoll_wait(store,&stored,1,0)==0);
 CHECK(fdinfo(fd,child));int zombie=pidopen(child,0);CHECK(zombie>=0);CHECK(pidsignal(zombie,0)==0);
 CHECK(waitid(P_PIDFD,fd,&info,WEXITED)==0&&info.si_pid==child&&info.si_status==37);
 int stored_ready=epoll_wait(store,&stored,1,1000);
 if(stored_ready==0)puts("LINUX_PIDFD_REAP_HUP_UNAVAILABLE"); /* Linux 6.8 */
 else{
  CHECK(stored_ready==1&&stored.data.u64==0x123457&&stored.events==EPOLLHUP);
  puts("LINUX_PIDFD_REAP_ONLY_PASS");
 }
 CHECK(epoll_ctl(store,EPOLL_CTL_DEL,fd,NULL)==0&&close(store)==0);
 CHECK(fdinfo(fd,-1)&&fdinfo(zombie,-1));poller.revents=0;CHECK(poll(&poller,1,0)==1&&(poller.revents&POLLIN));printf("PIDFD_REAP_POLL=%x\n",poller.revents);
 CHECK(pidsignal(fd,0)==-1&&errno==ESRCH);CHECK(waitid(P_PIDFD,fd,&info,WEXITED|WNOHANG)==-1&&errno==ECHILD);
 close(zombie);close(ep);close(fd);
 child=fork();CHECK(child>=0);if(!child){for(;;)pause();}
 fd=pidopen(child,0);CHECK(fd>=0&&pidsignal(fd,SIGKILL)==0);
 CHECK(waitid(P_PIDFD,fd,&info,WEXITED)==0&&info.si_pid==child&&info.si_code==CLD_KILLED&&info.si_status==SIGKILL);
 close(fd);close(self);CHECK(!mounted||umount("/proc")==0);puts("LINUX_PIDFD_LIFECYCLE_PASS");return 0;
}
