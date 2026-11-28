#define _GNU_SOURCE
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include <sys/wait.h>
#include <sys/mount.h>
#ifndef __linux__
#include <sys/param.h>
#endif
#include <sys/resource.h>
#ifndef __linux__
#include <sys/sysctl.h>
#else
#include <sched.h>
#include <sys/vfs.h>
#endif
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <grp.h>
static pid_t child;
static char directory[128];
static int cleanup_error;
static void cleanup(void)
{
 if(child>0){kill(-child,SIGKILL);}
 if(!*directory)return;
 const char *names[]={"unused"};
 struct statfs rootfs;if(statfs(directory,&rootfs)){cleanup_error=1;return;}
 for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++){
  char path[256];snprintf(path,sizeof(path),"%s/%s",directory,names[i]);struct statfs fs;
  if(statfs(path,&fs)){if(errno!=ENOENT)cleanup_error=1;continue;}
  if(!memcmp(&fs.f_fsid,&rootfs.f_fsid,sizeof(fs.f_fsid)))continue;
#ifndef __linux__
  if(strcmp(fs.f_fstypename,"rdcgroup")&&strcmp(fs.f_fstypename,"rdsysfs")&&strcmp(fs.f_fstypename,"rdprocfs")){cleanup_error=1;continue;}
  if(unmount(path,MNT_FORCE)){perror("SOCKET_UNMOUNT");cleanup_error=1;}
#else
  if(umount2(path,MNT_DETACH)){perror("SOCKET_UNMOUNT");cleanup_error=1;}
#endif
 }
}
static void timeout(int sig){(void)sig;cleanup();_exit(124);}
static int native_stream_control(const char *root)
{
 struct sockaddr_un address={.sun_family=AF_UNIX};
 if(snprintf(address.sun_path,sizeof(address.sun_path),"%s/native",root)>=(int)sizeof(address.sun_path))return 1;
 socklen_t length=(socklen_t)(offsetof(struct sockaddr_un,sun_path)+strlen(address.sun_path)+1);
#ifndef __linux__
 address.sun_len=(unsigned char)length;
#endif
 int listener=socket(AF_UNIX,SOCK_STREAM,0),client=socket(AF_UNIX,SOCK_STREAM,0);
 if(listener<0||client<0||bind(listener,(struct sockaddr *)&address,length)||listen(listener,8)||connect(client,(struct sockaddr *)&address,length))return 1;
 int server=accept(listener,NULL,NULL),file=open("/dev/null",O_RDONLY);if(server<0||file<0)return 1;
 char byte='N';struct iovec iov={&byte,1};union {struct cmsghdr align;unsigned char bytes[CMSG_SPACE(sizeof(int))];} control={0};
 struct msghdr message={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control.bytes)};
 struct cmsghdr *header=CMSG_FIRSTHDR(&message);header->cmsg_level=SOL_SOCKET;header->cmsg_type=SCM_RIGHTS;header->cmsg_len=CMSG_LEN(sizeof(int));memcpy(CMSG_DATA(header),&file,sizeof(file));
 if(sendmsg(client,&message,0)!=1||close(file))return 1;
 byte=0;memset(&control,0,sizeof(control));if(recvmsg(server,&message,0)!=1||byte!='N')return 1;
 header=CMSG_FIRSTHDR(&message);if(!header||header->cmsg_level!=SOL_SOCKET||header->cmsg_type!=SCM_RIGHTS||header->cmsg_len!=CMSG_LEN(sizeof(int)))return 1;
 int received=-1;memcpy(&received,CMSG_DATA(header),sizeof(received));
 if(received<0||fcntl(received,F_GETFD)!=0||close(received)||close(client)||close(server)||close(listener)||unlink(address.sun_path))return 1;
 puts("NATIVE_STREAM_RIGHTS_CONTROL_PASS");return 0;
}
int main(int argc,char **argv)
{
 int foreign=argc>=3&&!strcmp(argv[2],"foreign"),nonroot=argc>=3&&!strcmp(argv[argc-1],"nonroot"),foreign_listener=-1;
 if(geteuid()||argc<2||argc>4||(argc==3&&!foreign&&!nonroot)||(argc==4&&(!foreign||!nonroot)))return 2;
#ifdef __linux__
 if(foreign)return 2; /* This tests an explicit XNU domain boundary. */
#endif
 setvbuf(stdout,NULL,_IONBF,0);
 int control_pair[2];if(socketpair(AF_UNIX,SOCK_DGRAM,0,control_pair))return 2;
 close(control_pair[1]);char byte;errno=0;ssize_t peer_result=recv(control_pair[0],&byte,1,MSG_DONTWAIT);int peer_error=errno;close(control_pair[0]);
#ifdef __linux__
 if(peer_result!=-1||peer_error!=EAGAIN)return 2;
#else
 if(peer_result!=-1||peer_error!=ECONNRESET)return 2;
#endif
 puts("NATIVE_DATAGRAM_PEER_CLOSE_CONTROL_PASS");

 atexit(cleanup);signal(SIGALRM,timeout);alarm(20);
 char template[]="/var/tmp/rdxnu-sockets-XXXXXX";char *root=mkdtemp(template);if(!root)return 2;
 if(chmod(root,0777))return 2;
 snprintf(directory,sizeof(directory),"%s",root);char path[256];
 if(native_stream_control(root))return 2;
 if(foreign){
  struct sockaddr_un address={.sun_family=AF_UNIX};
  if(snprintf(address.sun_path,sizeof(address.sun_path),"%s/foreign",root)>=(int)sizeof(address.sun_path))return 2;
  socklen_t length=(socklen_t)(offsetof(struct sockaddr_un,sun_path)+strlen(address.sun_path)+1);
#ifndef __linux__
  address.sun_len=(unsigned char)length;
#endif
  foreign_listener=socket(AF_UNIX,SOCK_STREAM,0);
  if(foreign_listener<0||bind(foreign_listener,(struct sockaddr *)&address,length)||chmod(address.sun_path,0777)||listen(foreign_listener,8)||fcntl(foreign_listener,F_SETFL,O_NONBLOCK))return 2;
 }
 snprintf(path,sizeof(path),"%s/probe",root);int in=open(argv[1],O_RDONLY),out=open(path,O_CREAT|O_EXCL|O_WRONLY,0755);if(in<0||out<0)return 2;
 char buf[16384];ssize_t got;while((got=read(in,buf,sizeof(buf)))>0){ssize_t at=0;while(at<got){ssize_t n=write(out,buf+at,got-at);if(n<=0)return 2;at+=n;}}if(got<0)return 2;close(in);close(out);
 const char *names[]={"unused"};for(unsigned i=0;i<1;i++){snprintf(path,sizeof(path),"%s/%s",root,names[i]);if(mkdir(path,0755))return 2;}
 child=fork();if(child<0)return 2;
 if(!child){struct rlimit limit={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&limit))_exit(120);
#ifdef __linux__
  if(unshare(CLONE_NEWNS)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)){perror("reference namespace");_exit(121);}
#else
  uint32_t command=1;uint64_t key;size_t bytes=sizeof(key);if(sysctlbyname("kern.rdxnu_linux_domain",&key,&bytes,&command,sizeof(command)))_exit(121);
#endif
  if(chroot(root)||chdir("/"))_exit(122);
  if(foreign_listener>=0)close(foreign_listener);
  if(nonroot&&(setgroups(0,NULL)||setgid(65534)||setuid(65534)))_exit(126);
  char *args[]={"/probe",NULL},*env[]={NULL};execve(args[0],args,env);_exit(123);
 }
 int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;alarm(0);printf("NATIVE_SOCKET_CHILD_STATUS=%d\n",status);
 if(foreign_listener>=0){
  errno=0;int accepted=accept(foreign_listener,NULL,NULL);
  if(accepted!=-1||errno!=EAGAIN||close(foreign_listener))return 2;
  snprintf(path,sizeof(path),"%s/foreign",root);if(unlink(path))return 2;
  puts("NATIVE_FOREIGN_LISTENER_EMPTY_PASS");
 }
 cleanup();for(unsigned i=0;i<1;i++){snprintf(path,sizeof(path),"%s/%s",root,names[i]);rmdir(path);}snprintf(path,sizeof(path),"%s/probe",root);unlink(path);rmdir(root);*directory=0;
 if(cleanup_error||!WIFEXITED(status)||WEXITSTATUS(status))return 1;
 puts("NATIVE_SOCKET_CONTROL_PASS");return 0;
}
