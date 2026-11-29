#define _GNU_SOURCE
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <grp.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"SERVICE_IPC_CHECK line=%d %s errno=%d\n",__LINE__,#x,errno);exit(1);}}while(0)
static void reap(pid_t pid){int status;CHECK(waitpid(pid,&status,0)==pid&&WIFEXITED(status)&&WEXITSTATUS(status)==0);}
static void abstract_connection(int type){
 struct sockaddr_un address={.sun_family=AF_UNIX};
 int n=snprintf(address.sun_path+1,sizeof(address.sun_path)-1,"rdxnu-%ld",(long)getpid());CHECK(n>0);
 /* Embedded NUL and the explicit length are part of the abstract key. */
 address.sun_path[n+2]='X';socklen_t length=(socklen_t)(offsetof(struct sockaddr_un,sun_path)+n+3);
 int listener=socket(AF_UNIX,type|SOCK_CLOEXEC,0),collision=socket(AF_UNIX,type,0);CHECK(listener>=0&&collision>=0);
 CHECK(bind(listener,(void *)&address,length)==0&&listen(listener,8)==0);
 errno=0;CHECK(bind(collision,(void *)&address,length)==-1&&errno==EADDRINUSE);CHECK(close(collision)==0);
 int datagram=socket(AF_UNIX,SOCK_DGRAM,0);CHECK(datagram>=0&&bind(datagram,(void *)&address,length)==0&&close(datagram)==0);
 int client=socket(AF_UNIX,type,0);CHECK(client>=0);
 errno=0;CHECK(connect(client,(void *)&address,length-1)==-1&&errno==ECONNREFUSED);
 CHECK(connect(client,(void *)&address,length)==0);
 int accepted=accept4(listener,NULL,NULL,SOCK_CLOEXEC);CHECK(accepted>=0);
 CHECK(write(client,"bus",3)==3);char bytes[3];CHECK(read(accepted,bytes,3)==3&&!memcmp(bytes,"bus",3));
 CHECK(close(accepted)==0&&close(client)==0&&close(listener)==0);
 listener=socket(AF_UNIX,type,0);CHECK(listener>=0&&bind(listener,(void *)&address,length)==0&&close(listener)==0);
 puts(type==SOCK_STREAM?"LINUX_ABSTRACT_STREAM_LIFETIME_PASS":"LINUX_ABSTRACT_SEQPACKET_LIFETIME_PASS");
}
static void stream_credentials(void){
 int pair[2],enabled=1;CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair)==0);
 CHECK(setsockopt(pair[1],SOL_SOCKET,SO_PASSCRED,&enabled,sizeof(enabled))==0);
 struct ucred peer; socklen_t size=sizeof(peer);CHECK(getsockopt(pair[1],SOL_SOCKET,SO_PEERCRED,&peer,&size)==0&&peer.pid==getpid()&&peer.uid==0);
 pid_t child=fork();CHECK(child>=0);
 if(!child){CHECK(close(pair[1])==0&&setresgid(65534,65534,65534)==0&&setresuid(65534,65534,65534)==0);CHECK(write(pair[0],"C",1)==1);_exit(0);}
 CHECK(close(pair[0])==0);
 char byte=0;union {struct cmsghdr align;char bytes[CMSG_SPACE(sizeof(struct ucred))];} control={0};
 struct iovec iov={&byte,1};struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control)};
 CHECK(recvmsg(pair[1],&msg,MSG_CMSG_CLOEXEC)==1&&byte=='C'&&!(msg.msg_flags&MSG_CTRUNC));
 struct cmsghdr *header=CMSG_FIRSTHDR(&msg);CHECK(header&&header->cmsg_level==SOL_SOCKET&&header->cmsg_type==SCM_CREDENTIALS);
 struct ucred sender;memcpy(&sender,CMSG_DATA(header),sizeof(sender));CHECK(sender.pid==child&&sender.uid==65534&&sender.gid==65534);
 reap(child);size=sizeof(peer);CHECK(getsockopt(pair[1],SOL_SOCKET,SO_PEERCRED,&peer,&size)==0&&peer.pid==getpid()&&peer.uid==0);
 CHECK(close(pair[1])==0);puts("LINUX_STREAM_SEND_CREDENTIALS_PASS");
}
static void transferred_pidfd(int type){
 int life[2],ready[2],pair[2];CHECK(pipe2(life,O_CLOEXEC)==0&&pipe2(ready,O_CLOEXEC)==0&&socketpair(AF_UNIX,type|SOCK_CLOEXEC,0,pair)==0);
 pid_t target=fork();CHECK(target>=0);if(!target){char byte;CHECK(close(life[1])==0&&read(life[0],&byte,1)==1);_exit(0);}
 int pidfd=(int)syscall(SYS_pidfd_open,target,0);CHECK(pidfd>=0);
 pid_t receiver=fork();CHECK(receiver>=0);
 if(!receiver){
  CHECK(close(pidfd)==0&&close(pair[0])==0&&close(ready[0])==0&&close(life[0])==0&&close(life[1])==0);
  char byte=0;union {struct cmsghdr align;char bytes[CMSG_SPACE(sizeof(int))];} control={0};struct iovec iov={&byte,1};
  struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control)};
  struct pollfd socket_ready={pair[1],POLLIN,0};
  CHECK(poll(&socket_ready,1,3000)==1&&(socket_ready.revents&POLLIN));
  CHECK(recv(pair[1],&byte,1,MSG_PEEK|MSG_DONTWAIT)==1&&byte=='P');
  struct msghdr byte_only={.msg_iov=&iov,.msg_iovlen=1};
  byte=0;
  CHECK(recvmsg(pair[1],&byte_only,MSG_PEEK|MSG_DONTWAIT)==1&&byte=='P');
  CHECK(byte_only.msg_controllen==0&&(byte_only.msg_flags&MSG_CTRUNC));
  byte=0;
  CHECK(recvmsg(pair[1],&msg,MSG_CMSG_CLOEXEC)==1&&byte=='P'&&!(msg.msg_flags&MSG_CTRUNC));
  struct cmsghdr *header=CMSG_FIRSTHDR(&msg);CHECK(header&&header->cmsg_type==SCM_RIGHTS&&header->cmsg_level==SOL_SOCKET);
  int received=-1;memcpy(&received,CMSG_DATA(header),sizeof(received));CHECK(received>=0&&fcntl(received,F_GETFD)==FD_CLOEXEC);
  CHECK(syscall(SYS_pidfd_send_signal,received,0,NULL,0)==0);
  struct pollfd p={received,POLLIN,0};CHECK(poll(&p,1,0)==0&&write(ready[1],"R",1)==1);
  CHECK(poll(&p,1,3000)==1&&(p.revents&POLLIN));CHECK(close(received)==0);_exit(0);
 }
 CHECK(close(pair[1])==0&&close(ready[1])==0&&close(life[0])==0);
 union {struct cmsghdr align;char bytes[CMSG_SPACE(sizeof(int))];} control={0};char byte='P';struct iovec iov={&byte,1};
 struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control)};
 struct cmsghdr *header=CMSG_FIRSTHDR(&msg);header->cmsg_level=SOL_SOCKET;header->cmsg_type=SCM_RIGHTS;header->cmsg_len=CMSG_LEN(sizeof(int));memcpy(CMSG_DATA(header),&pidfd,sizeof(pidfd));
 CHECK(sendmsg(pair[0],&msg,MSG_NOSIGNAL)==1&&close(pidfd)==0);
 CHECK(read(ready[0],&byte,1)==1&&byte=='R'&&write(life[1],"X",1)==1);reap(target);reap(receiver);
 CHECK(close(pair[0])==0&&close(ready[0])==0&&close(life[1])==0);
 puts(type==SOCK_DGRAM?"LINUX_DATAGRAM_PIDFD_TRANSFER_PASS":"LINUX_STREAM_PIDFD_TRANSFER_PASS");
}
static void queue_and_disconnect(void){
 int pair[2];CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair)==0);
 int ep=epoll_create1(EPOLL_CLOEXEC);CHECK(ep>=0);struct epoll_event interest={.events=EPOLLIN|EPOLLRDHUP,.data.u64=123},event;
 CHECK(epoll_ctl(ep,EPOLL_CTL_ADD,pair[1],&interest)==0);
 CHECK(write(pair[0],"queued",6)==6);int queued=-1,available=-1;
 CHECK(ioctl(pair[0],TIOCOUTQ,&queued)==0&&queued>0&&ioctl(pair[1],FIONREAD,&available)==0&&available==6);
 CHECK(shutdown(pair[0],SHUT_WR)==0&&epoll_wait(ep,&event,1,1000)==1&&event.data.u64==123&&(event.events&EPOLLRDHUP)&&(event.events&EPOLLIN));
 char bytes[8];CHECK(read(pair[1],bytes,sizeof(bytes))==6&&!memcmp(bytes,"queued",6)&&read(pair[1],bytes,sizeof(bytes))==0);
 CHECK(ioctl(pair[0],TIOCOUTQ,&queued)==0&&queued==0);
 CHECK(close(pair[0])==0&&close(pair[1])==0&&close(ep)==0);puts("LINUX_UNIX_QUEUE_AND_RDHUP_PASS");
}
static void records_and_fifo(void){
 int pair[2];CHECK(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,pair)==0);
 CHECK(send(pair[0],"A",1,0)==1&&send(pair[0],"BC",2,0)==2);char bytes[8];
 CHECK(recv(pair[1],bytes,sizeof(bytes),0)==1&&bytes[0]=='A');
 CHECK(recv(pair[1],bytes,sizeof(bytes),0)==2&&!memcmp(bytes,"BC",2));
 CHECK(close(pair[0])==0&&close(pair[1])==0);
 char directory[]="/tmp/rdxnu-fifo-XXXXXX",path[128];CHECK(mkdtemp(directory));
 CHECK(snprintf(path,sizeof(path),"%s/control",directory)>0&&mkfifo(path,0600)==0);
 int fd=open(path,O_RDWR|O_NONBLOCK|O_CLOEXEC),ep=epoll_create1(EPOLL_CLOEXEC);CHECK(fd>=0&&ep>=0);
 struct epoll_event interest={.events=EPOLLIN,.data.u64=77},event;CHECK(epoll_ctl(ep,EPOLL_CTL_ADD,fd,&interest)==0);
 CHECK(epoll_wait(ep,&event,1,0)==0&&write(fd,"F",1)==1&&epoll_wait(ep,&event,1,1000)==1&&event.data.u64==77&&(event.events&EPOLLIN));
 CHECK(read(fd,bytes,sizeof(bytes))==1&&bytes[0]=='F'&&close(fd)==0&&close(ep)==0&&unlink(path)==0&&rmdir(directory)==0);
 puts("LINUX_SEQPACKET_RECORDS_AND_FIFO_EVENTS_PASS");
}
int main(void){
 setvbuf(stdout,NULL,_IONBF,0);CHECK(geteuid()==0);abstract_connection(SOCK_STREAM);abstract_connection(SOCK_SEQPACKET);stream_credentials();
 transferred_pidfd(SOCK_STREAM);transferred_pidfd(SOCK_DGRAM);queue_and_disconnect();records_and_fifo();
 pid_t child=fork();CHECK(child>=0);
 if(!child){CHECK(setgroups(0,NULL)==0&&setgid(65534)==0&&setuid(65534)==0);transferred_pidfd(SOCK_STREAM);transferred_pidfd(SOCK_DGRAM);_exit(0);}
 reap(child);puts("LINUX_UNPRIVILEGED_PIDFD_TRANSFER_PASS");
 puts("LINUX_SERVICE_BOOT_IPC_REFERENCE_PASS");return 0;
}
