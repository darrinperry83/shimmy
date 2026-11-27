/* Bounded diagnostic: native supervisor, original Linux libc. */
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <errno.h>
static pid_t child;
static void timeout(int s){(void)s;kill(child,SIGKILL);}
int main(int argc,char **argv){
 if(argc!=2||geteuid())return 2;
 signal(SIGALRM,timeout);child=fork();if(child<0)return 2;
 if(!child){struct rlimit core={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&core))return 3;
  unsigned command=1;unsigned long key;size_t size=sizeof(key);
  if(sysctlbyname("kern.rdxnu_linux_domain",&key,&size,&command,sizeof(command)))return 4;
  if(chroot(argv[1])||chdir("/"))return 5;
  char *args[]={"/usr/bin/spawn-probe",NULL},*env[]={NULL};execve(args[0],args,env);perror("exec");return 6;
 }
 alarm(20);int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 7;alarm(0);
 printf("SPAWN_CHILD_STATUS=%d\n",status);return WIFEXITED(status)?WEXITSTATUS(status):8;
}
