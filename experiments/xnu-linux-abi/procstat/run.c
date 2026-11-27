/* Bounded diagnostic: native supervisor, original Linux libc. */
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sys/mount.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
static pid_t child;
static void timeout(int s){(void)s;kill(-child,SIGKILL);kill(child,SIGKILL);}
int main(int argc,char **argv){
 if((argc!=2&&argc!=3)||geteuid())return 2;
 static volatile int cow;
 pid_t control=fork();if(control<0)return 11;
 if(!control){cow=1;_exit(37);}
 int checked=0;while(waitpid(control,&checked,0)<0)if(errno!=EINTR)return 12;
 if(cow||!WIFEXITED(checked)||WEXITSTATUS(checked)!=37)return 13;
 puts("NATIVE_PROCSTAT_COW_CONTROL_PASS");fflush(stdout);
 int nonroot=argc==3;if(nonroot&&strcmp(argv[2],"nonroot"))return 15;
 signal(SIGALRM,timeout);child=fork();if(child<0)return 2;
 if(!child){struct rlimit core={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&core))return 3;
  unsigned command=1;unsigned long key;size_t size=sizeof(key);
  if(sysctlbyname("kern.rdxnu_linux_domain",&key,&size,&command,sizeof(command)))return 4;
  if(chroot(argv[1])||chdir("/"))return 5;
  pid_t setup=fork();if(setup<0)return 16;
  if(!setup){char *args[]={"/usr/bin/procstat-probe","mount-only",NULL},*env[]={NULL};execve(args[0],args,env);_exit(17);}
  int prepared;while(waitpid(setup,&prepared,0)<0)if(errno!=EINTR)return 18;
  if(!WIFEXITED(prepared)||WEXITSTATUS(prepared))return 19;
  /* Use a finite native process limit for the unprivileged fixture. */
  if(nonroot){struct rlimit processes={128,128};
   if(setrlimit(RLIMIT_NPROC,&processes)||setgid(65534)||setuid(65534))return 14;}
  char *args[]={"/usr/bin/procstat-probe",NULL},*env[]={NULL};execve(args[0],args,env);perror("exec");return 6;
 }
 alarm(20);int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 7;alarm(0);
 char path[PATH_MAX];if(snprintf(path,sizeof(path),"%s/proc",argv[1])>=(int)sizeof(path))return 20;
 struct statfs fs;if(statfs(path,&fs)||strcmp(fs.f_fstypename,"rdprocfs")||unmount(path,MNT_FORCE))return 21;
 printf("PROCSTAT_CHILD_STATUS=%d\n",status);return WIFEXITED(status)?WEXITSTATUS(status):8;
}
