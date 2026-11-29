#define _GNU_SOURCE
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(e) do {if(!(e)){fprintf(stderr,"PROCSTAT_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 1;}}while(0)
struct snapshot {long pid;char comm[64],state;unsigned long long f[53];};
static int snapshot_fd(int fd,struct snapshot *s){
 char data[4096];if(lseek(fd,0,SEEK_SET)<0)return -1;
 ssize_t n=read(fd,data,sizeof(data)-1);if(n<=0)return -1;data[n]=0;
 char *left=strchr(data,'('),*right=strrchr(data,')');if(!left||!right||right<=left||right-left>63)return -1;
 memset(s,0,sizeof(*s));s->pid=strtol(data,NULL,10);memcpy(s->comm,left+1,(size_t)(right-left-1));
 char *p=right+1;while(*p==' ')p++;s->state=*p++;for(int i=4;i<=52;i++){
  while(*p==' ')p++;
  if(!*p||*p=='\n')return -1;
  char *end;
  s->f[i]=strtoull(p,&end,10);if(end==p)return -1;p=end;
 }
 return (*p=='\n'&&p[1]==0)?0:-1;
}
static int snapshot(pid_t pid,struct snapshot *s){char path[64];snprintf(path,sizeof(path),"/proc/%d/stat",pid);int fd=open(path,O_RDONLY);if(fd<0)return -1;int r=snapshot_fd(fd,s);close(fd);return r;}
static unsigned long long ns(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))abort();return (unsigned long long)t.tv_sec*1000000000+t.tv_nsec;}
static void reload_handler(int unused){(void)unused;}
static int proc_attribute_isolation(void){
 FILE *parent=fopen("/proc/self/oom_score_adj","re");CHECK(parent);
 int score;CHECK(fscanf(parent,"%d",&score)==1&&score<1000);
 pid_t child=fork();CHECK(child>=0);
 if(!child){
  FILE *adjust=fopen("/proc/self/oom_score_adj","we");
  if(!adjust||fprintf(adjust,"%d\n",score+1)<0||fclose(adjust))_exit(1);
  adjust=fopen("/proc/self/oom_score_adj","re");
  int observed;
  if(!adjust||fscanf(adjust,"%d",&observed)!=1||observed!=score+1||fclose(adjust))_exit(2);
  _exit(0);
 }
 int status;
 CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 int observed;
 CHECK(fseek(parent,0,SEEK_SET)==0&&fscanf(parent,"%d",&observed)==1&&observed==score);
 CHECK(fclose(parent)==0);return 0;
}
static int proc_attributes(void){
 struct sigaction action={.sa_handler=reload_handler},old_hup,old_usr;
 CHECK(sigemptyset(&action.sa_mask)==0&&sigaction(SIGHUP,&action,&old_hup)==0);
 action.sa_handler=SIG_IGN;CHECK(sigaction(SIGUSR2,&action,&old_usr)==0);
 sigset_t mask,previous;
 CHECK(sigemptyset(&mask)==0&&sigaddset(&mask,SIGHUP)==0&&sigprocmask(SIG_BLOCK,&mask,&previous)==0);
 FILE *status=fopen("/proc/self/status","re");CHECK(status);
 unsigned long long blocked=0,caught=0,ignored=0;char line[512];
 while(fgets(line,sizeof(line),status)){
  if(strncmp(line,"SigBlk:",7)==0)CHECK(sscanf(line+7,"%llx",&blocked)==1);
  if(strncmp(line,"SigCgt:",7)==0)CHECK(sscanf(line+7,"%llx",&caught)==1);
  if(strncmp(line,"SigIgn:",7)==0)CHECK(sscanf(line+7,"%llx",&ignored)==1);
 }
 CHECK(fclose(status)==0);
 CHECK((blocked&1)&&sigprocmask(SIG_SETMASK,&previous,NULL)==0);
 CHECK((caught&1)&&!(caught&(1ULL<<(SIGUSR2-1))));
 CHECK((ignored&(1ULL<<(SIGUSR2-1)))&&!(ignored&1));
 CHECK(sigaction(SIGHUP,&old_hup,NULL)==0&&sigaction(SIGUSR2,&old_usr,NULL)==0);
 const char *limits[]={"/proc/sys/fs/file-max","/proc/sys/fs/nr_open",
    "/proc/sys/kernel/pid_max","/proc/sys/kernel/threads-max","/proc/sys/kernel/cap_last_cap"};
 unsigned long long values[sizeof(limits)/sizeof(limits[0])];
 for(size_t i=0;i<sizeof(limits)/sizeof(limits[0]);i++){
  FILE *value=fopen(limits[i],"re");CHECK(value);
  CHECK(fscanf(value,"%llu",&values[i])==1&&values[i]>0&&fclose(value)==0);
 }
 CHECK(values[2]>(unsigned)getpid()&&values[4]<64);
 CHECK(prctl(PR_CAPBSET_READ,values[4],0UL,0UL,0UL)>=0);
 errno=0;CHECK(prctl(PR_CAPBSET_READ,values[4]+1,0UL,0UL,0UL)==-1&&errno==EINVAL);
 FILE *usage=fopen("/proc/sys/fs/file-nr","re");CHECK(usage);
 unsigned long long allocated,unused,maximum;
 CHECK(fscanf(usage,"%llu %llu %llu",&allocated,&unused,&maximum)==3&&fclose(usage)==0);
 CHECK(maximum==values[0]&&unused<=allocated);
 CHECK(proc_attribute_isolation()==0);
 puts("LINUX_PROCSTAT_BOOT_ATTRIBUTES_PASS");return 0;
}
int main(int argc,char **argv){
 if(argc==2&&!strcmp(argv[1],"mount-only"))return access("/proc/self/status",F_OK)==0?0:mount("proc","/proc","proc",0,NULL)?3:0;
 if(argc==3&&!strcmp(argv[1],"exec-child")){
  struct snapshot s;CHECK(snapshot(getpid(),&s)==0);int fd=atoi(argv[2]);CHECK(write(fd,&s,sizeof(s))==sizeof(s));char byte;CHECK(read(fd,&byte,1)==-1&&errno==EBADF);return 0;
 }
 CHECK(proc_attributes()==0);
 struct snapshot a,b;CHECK(snapshot(getpid(),&a)==0);CHECK(a.pid==getpid()&&a.f[4]==(unsigned)getppid());
 CHECK(a.f[5]==(unsigned)getpgrp()&&a.f[6]==(unsigned)getsid(0));CHECK(a.f[20]>=1&&a.f[22]>0&&a.f[23]>0&&a.f[24]>0);
 CHECK(a.f[22]<=ns()/10000000+1);CHECK(a.f[38]==SIGCHLD);
 CHECK(prctl(PR_SET_NAME,"rd ) stat (",0,0,0)==0);CHECK(snapshot(getpid(),&b)==0&&!strcmp(b.comm,"rd ) stat ("));
 CHECK(a.f[22]==b.f[22]);unsigned long long end=ns()+120000000;volatile unsigned long spin=0;while(ns()<end)spin++;
 CHECK(spin&&snapshot(getpid(),&b)==0&&b.f[14]+b.f[15]>a.f[14]+a.f[15]);
 int ready[2],ack[2];CHECK(pipe(ready)==0&&pipe(ack)==0);pid_t child=fork();CHECK(child>=0);
 if(!child){close(ready[0]);close(ack[1]);struct snapshot before;if(snapshot(getpid(),&before)||write(ready[1],&before,sizeof(before))!=sizeof(before))_exit(91);
  char byte;if(read(ack[0],&byte,1)!=1)_exit(92);char number[24];snprintf(number,sizeof(number),"%d",ready[1]);char *args[]={argv[0],"exec-child",number,NULL};execv(argv[0],args);_exit(93);}
 close(ready[1]);close(ack[0]);struct snapshot before,after;CHECK(read(ready[0],&before,sizeof(before))==sizeof(before));
 CHECK(snapshot(child,&b)==0&&b.pid==child&&b.f[4]==(unsigned)getpid()&&b.f[22]==before.f[22]);
 char path[64];snprintf(path,sizeof(path),"/proc/%d/stat",child);int held=open(path,O_RDONLY);CHECK(held>=0);
 CHECK(kill(child,SIGSTOP)==0);int status;CHECK(waitpid(child,&status,WUNTRACED)==child&&WIFSTOPPED(status));
 CHECK(snapshot(child,&b)==0&&b.state=='T');CHECK(kill(child,SIGCONT)==0&&write(ack[1],"Y",1)==1);
 CHECK(read(ready[0],&after,sizeof(after))==sizeof(after));CHECK(after.pid==child&&after.f[22]==before.f[22]&&after.f[4]==(unsigned)getpid());
 CHECK(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
 CHECK(lseek(held,0,SEEK_SET)==0);char byte;CHECK(read(held,&byte,1)==-1&&(errno==ESRCH||errno==ENOENT));close(held);
 CHECK(snapshot(child,&b)==-1&&(errno==ENOENT||errno==ESRCH));close(ready[0]);close(ack[1]);
 puts("LINUX_PROCSTAT_IDENTITY_PASS");return 0;
}
