/* Native Darwin control remains native while a static Linux ELF tests signals. */
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#include <sys/sysctl.h>
static pid_t child;
static void expired(int signal){(void)signal;if(child>0)kill(child,SIGKILL);_exit(124);}
int main(int argc,char **argv)
{
 if(argc!=2)return 2;
 setbuf(stdout,NULL);pid_t parent=getpid();signal(SIGALRM,expired);alarm(15);
 child=fork();if(child<0)return 2;
 if(!child){
  uint32_t command=1;uint64_t domain=0;size_t size=sizeof(domain);
  if(setsid()<0||sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command))||!domain)_exit(122);
  struct rlimit core={0,0};if(setrlimit(RLIMIT_CORE,&core))_exit(120);
  char *args[]={argv[1],"bounds",NULL},*env[]={NULL};execve(args[0],args,env);perror("signal exec");_exit(121);}
 int status=0;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;
 alarm(0);printf("NATIVE_SIGNAL_CHILD_STATUS=%d\n",status);
 if(getpid()!=parent||!WIFEXITED(status)||WEXITSTATUS(status))return 1;
 puts("NATIVE_QUEUED_SIGNAL_CONTROL_PASS");return 0;
}
