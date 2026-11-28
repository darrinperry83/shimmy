/* Bounded diagnostic: native supervisor, original Linux libc. */
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#ifndef RD_GUEST_PROBE
#define RD_GUEST_PROBE "/usr/bin/vfork-probe"
#endif
static pid_t child;
static void timeout(int s){(void)s;kill(-child,SIGKILL);kill(child,SIGKILL);}
int main(int argc,char **argv){
 if((argc<2||argc>4)||geteuid())return 2;
 static volatile int cow;
 pid_t control=fork();if(control<0)return 11;
 if(!control){cow=1;_exit(37);}
 int checked=0;while(waitpid(control,&checked,0)<0)if(errno!=EINTR)return 12;
 if(cow||!WIFEXITED(checked)||WEXITSTATUS(checked)!=37)return 13;
 puts("NATIVE_VFORK_COW_CONTROL_PASS");fflush(stdout);
 int nonroot=0,mm_only=0;
 for(int i=2;i<argc;i++){if(!strcmp(argv[i],"nonroot"))nonroot=1;else if(!strcmp(argv[i],"mm-only"))mm_only=1;else return 15;}
 signal(SIGALRM,timeout);child=fork();if(child<0)return 2;
 if(!child){struct rlimit core={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&core))return 3;
  unsigned command=1;unsigned long key;size_t size=sizeof(key);
  if(sysctlbyname("kern.rdxnu_linux_domain",&key,&size,&command,sizeof(command)))return 4;
  if(chroot(argv[1])||chdir("/"))return 5;
  /* A finite inherited hard limit avoids Darwin clamping an inherited root
   * NPROC infinity during the unprivileged rollback test. */
  if(nonroot){struct rlimit processes={128,128};
   if(setrlimit(RLIMIT_NPROC,&processes)||setgid(65534)||setuid(65534))return 14;}
  char *args[]={RD_GUEST_PROBE,mm_only?"mm-only":NULL,NULL},*env[]={NULL};execve(args[0],args,env);perror("exec");return 6;
 }
 alarm(20);int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 7;alarm(0);
 printf("VFORK_CHILD_STATUS=%d\n",status);return WIFEXITED(status)?WEXITSTATUS(status):8;
}
