#define _GNU_SOURCE
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"SERVICE_FILESYSTEM_CHECK line=%d %s errno=%d\n",__LINE__,#x,errno);exit(1);}}while(0)
int main(void){
 char directory[]="/tmp/rdxnu-watch-XXXXXX",first[128],second[128];CHECK(mkdtemp(directory));
 CHECK(snprintf(first,sizeof(first),"%s/first",directory)>0&&snprintf(second,sizeof(second),"%s/second",directory)>0);
 int fd=inotify_init1(IN_CLOEXEC|IN_NONBLOCK);CHECK(fd>=0);
 int watch=inotify_add_watch(fd,directory,IN_CREATE|IN_MOVED_FROM|IN_MOVED_TO|IN_DELETE);CHECK(watch>=0);
 CHECK(mkdir(first,0700)==0&&rename(first,second)==0&&rmdir(second)==0);
 union {struct inotify_event align;char bytes[2048];} events;
 ssize_t length=read(fd,events.bytes,sizeof(events));CHECK(length>0);unsigned seen=0,cookie=0;
 for(ssize_t at=0;at<length;){
  struct inotify_event *event=(void *)(events.bytes+at);CHECK(event->wd==watch&&event->len>0&&at+(ssize_t)sizeof(*event)+event->len<=length&&(event->mask&IN_ISDIR));
  if(event->mask&IN_CREATE){CHECK(!strcmp(event->name,"first"));seen|=1;}
  if(event->mask&IN_MOVED_FROM){CHECK(!strcmp(event->name,"first")&&event->cookie);cookie=event->cookie;seen|=2;}
  if(event->mask&IN_MOVED_TO){CHECK(!strcmp(event->name,"second")&&cookie&&event->cookie==cookie);seen|=4;}
  if(event->mask&IN_DELETE){CHECK(!strcmp(event->name,"second"));seen|=8;}
  at+=(ssize_t)sizeof(*event)+event->len;
 }
 CHECK(seen==15&&inotify_rm_watch(fd,watch)==0&&close(fd)==0&&rmdir(directory)==0);
 puts("LINUX_DIRECTORY_CREATE_RENAME_REMOVE_WATCH_PASS");return 0;
}
