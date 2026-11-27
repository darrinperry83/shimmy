#define _GNU_SOURCE
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mount.h>
#include <sys/resource.h>
#ifndef __linux__
#include <sys/sysctl.h>
#else
#include <sched.h>
#endif
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
static pid_t child;
static char directory[128];
static void cleanup(void)
{if(child>0)kill(-child,SIGKILL);const char *names[]={"cg","proc"};for(unsigned i=0;i<2&&*directory;i++){char path[256];snprintf(path,sizeof(path),"%s/%s",directory,names[i]);
#ifdef __linux__
 (void)umount2(path,MNT_DETACH);
#else
 (void)unmount(path,MNT_FORCE);
#endif
}}
static void timeout(int sig){(void)sig;cleanup();_exit(124);}
int main(int argc,char **argv)
{
 if(argc!=2||geteuid())return 2;
 setvbuf(stdout,NULL,_IONBF,0);
 atexit(cleanup);signal(SIGALRM,timeout);alarm(20);
 char template[]="/var/tmp/rdxnu-cgroup-XXXXXX";char *root=mkdtemp(template);if(!root)return 2;
 snprintf(directory,sizeof(directory),"%s",root);char path[256];
 snprintf(path,sizeof(path),"%s/probe",root);int in=open(argv[1],O_RDONLY),out=open(path,O_CREAT|O_EXCL|O_WRONLY,0755);if(in<0||out<0)return 2;
 char buf[16384];ssize_t got;while((got=read(in,buf,sizeof(buf)))>0){ssize_t at=0;while(at<got){ssize_t n=write(out,buf+at,got-at);if(n<=0)return 2;at+=n;}}if(got<0)return 2;close(in);close(out);
 const char *names[]={"cg","proc"};for(unsigned i=0;i<2;i++){snprintf(path,sizeof(path),"%s/%s",root,names[i]);if(mkdir(path,0755))return 2;}
 child=fork();if(child<0)return 2;
 if(!child){struct rlimit limit={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&limit))_exit(120);
#ifdef __linux__
  if(unshare(CLONE_NEWNS|CLONE_NEWCGROUP)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)){perror("reference namespace");_exit(121);}
#else
  uint32_t command=1;uint64_t key;size_t bytes=sizeof(key);if(sysctlbyname("kern.rdxnu_linux_domain",&key,&bytes,&command,sizeof(command)))_exit(121);
#endif
  if(chroot(root)||chdir("/"))_exit(122);
  char *args[]={"/probe",NULL},*env[]={NULL};execve(args[0],args,env);_exit(123);
 }
 int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;alarm(0);printf("NATIVE_CGROUP_CHILD_STATUS=%d\n",status);
 cleanup();for(unsigned i=0;i<2;i++){snprintf(path,sizeof(path),"%s/%s",root,names[i]);rmdir(path);}snprintf(path,sizeof(path),"%s/probe",root);unlink(path);rmdir(root);*directory=0;
 if(!WIFEXITED(status)||WEXITSTATUS(status))return 1;
 puts("NATIVE_CGROUP_CONTROL_PASS");return 0;
}
