#define _GNU_SOURCE
#include <sys/mount.h>
#include <sys/wait.h>
#include <sched.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"SERVICE_MOUNT_CHECK line=%d %s errno=%d\n",__LINE__,#x,errno);exit(1);}}while(0)
static int visible(int fd,const char *path){
 CHECK(lseek(fd,0,SEEK_SET)==0);char buf[32768];ssize_t n=read(fd,buf,sizeof(buf)-1);CHECK(n>=0);buf[n]=0;return strstr(buf,path)!=NULL;
}
int main(int argc,char **argv){
 CHECK(argc==2&&!strcmp(argv[1],"--domain-root"));
 /* The reference runner supplies a private Linux mount namespace; the XNU
  * runner must supply its owned, isolated initial domain root before exec. */
 char path[]="/tmp/rdxnu-service-mount-XXXXXX";CHECK(mkdtemp(path));
 int fd=open("/proc/self/mountinfo",O_RDONLY|O_CLOEXEC);CHECK(fd>=0&&!visible(fd,path));
 struct pollfd event={fd,POLLPRI,0};CHECK(poll(&event,1,0)==0);
 pid_t child=fork();CHECK(child>=0);
 if(!child){CHECK(mount("tmpfs",path,"tmpfs",MS_NOSUID|MS_NODEV,"mode=1777,size=8m,nr_inodes=1024")==0);_exit(0);}
 int status;CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 CHECK(poll(&event,1,1000)==1&&(event.revents&POLLPRI)&&visible(fd,path));
 event.revents=0;CHECK(poll(&event,1,0)==0);
 CHECK(umount2(path,0)==0&&poll(&event,1,1000)==1&&(event.revents&POLLPRI)&&!visible(fd,path));
 CHECK(close(fd)==0&&rmdir(path)==0);puts("LINUX_CHILD_MOUNT_VISIBILITY_NOTIFY_PASS");return 0;
}
