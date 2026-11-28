#define _GNU_SOURCE
#include <sys/inotify.h>
#include <sys/epoll.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"INOTIFY_CLOSE_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
static int empty(int fd){char buffer[64];errno=0;return read(fd,buffer,sizeof(buffer))==-1&&errno==EAGAIN;}
static int event(int fd,int wd,uint32_t mask){
 struct inotify_event e;ssize_t n=read(fd,&e,sizeof(e));
 if(n!=sizeof(e)||e.wd!=wd||e.mask!=mask||e.cookie||e.len){fprintf(stderr,"EVENT n=%ld wd=%d mask=%x expected=%d:%x\n",(long)n,e.wd,e.mask,wd,mask);return 0;}
 return 1;
}
static int named_event(int fd,int wd,uint32_t mask,const char *name){
 union { struct inotify_event event; char bytes[256]; } data={0};
 ssize_t n=read(fd,data.bytes,sizeof(data.bytes));
 const struct inotify_event *e=&data.event;
 return n>=(ssize_t)sizeof(*e)&&n==(ssize_t)(sizeof(*e)+e->len)&&e->wd==wd&&
        e->mask==mask&&!e->cookie&&e->len>strlen(name)&&!strcmp(e->name,name);
}
static int attribute_watches(void){
 const char *path="/tmp/attr-file",*link="/tmp/attr-link";
 int fd=open(path,O_CREAT|O_EXCL|O_RDWR,0600);
 CHECK(fd>=0&&close(fd)==0&&symlink("attr-file",link)==0);
 int direct=inotify_init1(IN_NONBLOCK|IN_CLOEXEC),parent=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
 CHECK(direct>=0&&parent>=0);
 int directory=inotify_add_watch(parent,"/tmp",IN_ATTRIB|IN_MODIFY|IN_CREATE|IN_MOVED_TO);
 int file=inotify_add_watch(direct,path,IN_ATTRIB),symlink_wd=inotify_add_watch(direct,link,IN_ATTRIB|IN_DONT_FOLLOW);
 CHECK(directory>0&&file>0&&symlink_wd>0&&file!=symlink_wd);
 CHECK(chmod(path,0644)==0&&event(direct,file,IN_ATTRIB)&&empty(direct));
 CHECK(named_event(parent,directory,IN_ATTRIB,"attr-file"));
 fd=open(path,O_WRONLY);
 CHECK(fd>=0&&write(fd,"x",1)==1&&close(fd)==0);
 CHECK(named_event(parent,directory,IN_MODIFY,"attr-file")&&empty(parent)&&empty(direct));
 CHECK(close(parent)==0&&close(direct)==0&&unlink(link)==0&&unlink(path)==0);
 return 0;
}
int main(void){
 CHECK(mount("tmpfs","/tmp","tmpfs",MS_NOSUID|MS_NODEV,"mode=1777,size=4m")==0);
 CHECK(attribute_watches()==0);
 const char *path="/tmp/close-file",*alias="/tmp/close-alias";
 int fd=open(path,O_CREAT|O_EXCL|O_RDWR,0600);CHECK(fd>=0&&close(fd)==0);
 int ino=inotify_init1(IN_NONBLOCK|IN_CLOEXEC),ep=epoll_create1(EPOLL_CLOEXEC);CHECK(ino>=0&&ep>=0);
 CHECK(fcntl(ino,F_GETFD)==FD_CLOEXEC&&(fcntl(ino,F_GETFL)&O_NONBLOCK));
 int wd=inotify_add_watch(ino,path,IN_CLOSE);CHECK(wd>0&&empty(ino));
 struct epoll_event poll={.events=EPOLLIN,.data.u64=19};CHECK(epoll_ctl(ep,EPOLL_CTL_ADD,ino,&poll)==0);
 fd=open(path,O_RDONLY);CHECK(fd>=0);int copy=dup(fd);CHECK(copy>=0&&close(fd)==0&&empty(ino));
 CHECK(close(copy)==0&&epoll_wait(ep,&poll,1,1000)==1&&poll.data.u64==19);
 char small[15];errno=0;CHECK(read(ino,small,sizeof(small))==-1&&errno==EINVAL);
 CHECK(event(ino,wd,IN_CLOSE_NOWRITE)&&empty(ino));
 fd=open(path,O_WRONLY);CHECK(fd>=0&&close(fd)==0&&event(ino,wd,IN_CLOSE_WRITE));
 int broker=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);CHECK(broker>=0);
 int directory=inotify_add_watch(broker,"/tmp",IN_CLOSE_WRITE|IN_DELETE|IN_MOVED_TO|IN_MOVED_FROM);
 CHECK(directory>0&&empty(broker));
 fd=open(path,O_RDONLY);CHECK(fd>=0&&close(fd)==0&&event(ino,wd,IN_CLOSE_NOWRITE)&&empty(broker));
 fd=open(path,O_WRONLY);CHECK(fd>=0);
 copy=dup(fd);CHECK(copy>=0&&close(fd)==0&&empty(broker));
 CHECK(write(copy,"x",1)==1&&empty(broker));
 CHECK(close(copy)==0&&event(ino,wd,IN_CLOSE_WRITE)&&named_event(broker,directory,IN_CLOSE_WRITE,"close-file"));
 CHECK(empty(broker)&&close(broker)==0);
 CHECK(inotify_add_watch(ino,path,IN_CLOSE_NOWRITE)==wd);
 fd=open(path,O_WRONLY);CHECK(fd>=0&&close(fd)==0&&empty(ino));
 errno=0;CHECK(inotify_add_watch(ino,path,IN_CLOSE|IN_MASK_CREATE)==-1&&errno==EEXIST);
 CHECK(inotify_add_watch(ino,path,IN_CLOSE_WRITE|IN_MASK_ADD)==wd);
 CHECK(link(path,alias)==0&&inotify_add_watch(ino,alias,IN_CLOSE)==wd);
 CHECK(rename(path,"/tmp/close-renamed")==0);
 fd=open(alias,O_RDONLY);CHECK(fd>=0&&close(fd)==0&&event(ino,wd,IN_CLOSE_NOWRITE));
 int other=inotify_init1(IN_NONBLOCK),ow=inotify_add_watch(other,alias,IN_CLOSE_WRITE);CHECK(other>=0&&ow>0);
 pid_t child=fork();CHECK(child>=0);
 if(!child){int f=open(alias,O_WRONLY);if(f<0||close(f))_exit(202);_exit(0);}
 int status=0;CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 CHECK(event(ino,wd,IN_CLOSE_WRITE)&&event(other,ow,IN_CLOSE_WRITE));
 CHECK(inotify_rm_watch(other,ow)==0&&event(other,ow,IN_IGNORED)&&close(other)==0);
 CHECK(inotify_add_watch(ino,alias,IN_CLOSE_NOWRITE|IN_ONESHOT)==wd);
 fd=open(alias,O_RDONLY);CHECK(fd>=0&&close(fd)==0);
 CHECK(event(ino,wd,IN_CLOSE_NOWRITE)&&event(ino,wd,IN_IGNORED)&&empty(ino));
 errno=0;CHECK(inotify_rm_watch(ino,wd)==-1&&errno==EINVAL);
 wd=inotify_add_watch(ino,alias,IN_CLOSE);CHECK(wd>0);
 /* An event-only watch must not make an otherwise idle mount busy. */
 CHECK(umount("/tmp")==0);
 CHECK(event(ino,wd,IN_UNMOUNT)&&event(ino,wd,IN_IGNORED)&&empty(ino));
 CHECK(mount("devtmpfs","/dev","devtmpfs",MS_NOSUID|MS_NOEXEC,"mode=0755,size=4m")==0);
 CHECK(mount("devpts","/dev/pts","devpts",MS_NOSUID|MS_NOEXEC,"newinstance,gid=5,mode=0620,ptmxmode=0666")==0);
 int master=open("/dev/ptmx",O_RDWR|O_NOCTTY);CHECK(master>=0);
 int unlocked=0,index=-1;CHECK(ioctl(master,TIOCSPTLCK,&unlocked)==0&&ioctl(master,TIOCGPTN,&index)==0);
 char terminal[64];CHECK(snprintf(terminal,sizeof(terminal),"/dev/pts/%d",index)>0);
 wd=inotify_add_watch(ino,terminal,IN_CLOSE);CHECK(wd>0);
 fd=open(terminal,O_RDWR|O_NOCTTY);CHECK(fd>=0&&isatty(fd));
 CHECK(close(fd)==0&&event(ino,wd,IN_CLOSE_WRITE));
 CHECK(inotify_rm_watch(ino,wd)==0&&event(ino,wd,IN_IGNORED)&&close(master)==0);
 CHECK(close(ep)==0&&close(ino)==0);
 puts("LINUX_INOTIFY_CLOSE_PASS");return 0;
}
