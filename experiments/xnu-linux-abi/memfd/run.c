#define _GNU_SOURCE
#include <sys/types.h>
#include <sys/stat.h>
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
 const char *names[]={"mem"};
 struct statfs rootfs;if(statfs(directory,&rootfs)){cleanup_error=1;return;}
 for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++){
  char path[256];snprintf(path,sizeof(path),"%s/%s",directory,names[i]);struct statfs fs;
  if(statfs(path,&fs)){if(errno!=ENOENT)cleanup_error=1;continue;}
  if(!memcmp(&fs.f_fsid,&rootfs.f_fsid,sizeof(fs.f_fsid)))continue;
#ifndef __linux__
  if(strcmp(fs.f_fstypename,"tmpfs")){cleanup_error=1;continue;}
  if(unmount(path,MNT_FORCE)){perror("MEMFD_UNMOUNT");cleanup_error=1;}
#else
  if(umount2(path,MNT_DETACH)){perror("MEMFD_UNMOUNT");cleanup_error=1;}
#endif
 }
}
static void timeout(int sig){(void)sig;cleanup();_exit(124);}
int main(int argc,char **argv)
{
 if((argc!=2&&argc!=3)||geteuid())return 2;
 int nonroot=argc==3&&!strcmp(argv[2],"nonroot");if(argc==3&&!nonroot)return 2;
 setvbuf(stdout,NULL,_IONBF,0);
 atexit(cleanup);signal(SIGALRM,timeout);alarm(20);
 char template[]="/var/tmp/rdxnu-memfd-XXXXXX";char *root=mkdtemp(template);if(!root)return 2;
 snprintf(directory,sizeof(directory),"%s",root);if(chmod(root,0755))return 2;char path[256];
 snprintf(path,sizeof(path),"%s/probe",root);int in=open(argv[1],O_RDONLY),out=open(path,O_CREAT|O_EXCL|O_WRONLY,0755);if(in<0||out<0)return 2;
 char buf[16384];ssize_t got;while((got=read(in,buf,sizeof(buf)))>0){ssize_t at=0;while(at<got){ssize_t n=write(out,buf+at,got-at);if(n<=0)return 2;at+=n;}}if(got<0)return 2;close(in);close(out);
 snprintf(path,sizeof(path),"%s/ordinary",root);int control=open(path,O_CREAT|O_EXCL|O_RDWR,0666);if(control<0||fchmod(control,0666))return 2;
 if(write(control,"ab",2)!=2||lseek(control,1,SEEK_SET)!=1||fcntl(control,F_SETFL,O_APPEND)||pwrite(control,"Z",1,0)!=1||lseek(control,0,SEEK_CUR)!=1)return 2;
 char native_bytes[3]={0};
#ifdef __APPLE__
 if(pread(control,native_bytes,3,0)!=2||memcmp(native_bytes,"Zb",2))return 2;
#else
 if(pread(control,native_bytes,3,0)!=3||memcmp(native_bytes,"abZ",3))return 2;
#endif
 if(fcntl(control,F_SETFL,0)||ftruncate(control,0))return 2;
 close(control);puts("NATIVE_POSITIONED_IO_CONTROL_PASS");
 const char *names[]={"mem"};for(unsigned i=0;i<1;i++){snprintf(path,sizeof(path),"%s/%s",root,names[i]);if(mkdir(path,0755))return 2;}
 child=fork();if(child<0)return 2;
 if(!child){struct rlimit limit={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&limit))_exit(120);
#ifdef __linux__
  if(unshare(CLONE_NEWNS)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)){perror("reference namespace");_exit(121);}
#else
  uint32_t command=1;uint64_t key;size_t bytes=sizeof(key);if(sysctlbyname("kern.rdxnu_linux_domain",&key,&bytes,&command,sizeof(command)))_exit(121);
#endif
  if(chroot(root)||chdir("/"))_exit(122);
  if(nonroot&&(setgroups(0,NULL)||setgid(65534)||setuid(65534)))_exit(124);
  char *args[]={"/probe",NULL},*env[]={NULL};execve(args[0],args,env);_exit(123);
 }
 int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;alarm(0);printf("NATIVE_MEMFD_CHILD_STATUS=%d\n",status);
 cleanup();for(unsigned i=0;i<1;i++){snprintf(path,sizeof(path),"%s/%s",root,names[i]);rmdir(path);}snprintf(path,sizeof(path),"%s/probe",root);unlink(path);snprintf(path,sizeof(path),"%s/ordinary",root);unlink(path);rmdir(root);*directory=0;
 if(cleanup_error||!WIFEXITED(status)||WEXITSTATUS(status))return 1;
 puts("NATIVE_MEMFD_CONTROL_PASS");return 0;
}
