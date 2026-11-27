/* Native supervisor only; the diagnostic itself is an unchanged Linux ELF. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
static pid_t child;
static volatile sig_atomic_t expired;
static void timeout(int sig){(void)sig;expired=1;if(child>0)kill(-child,SIGKILL);}
int main(int argc,char **argv){
 if((argc!=2&&argc!=3)||geteuid()!=0||!strcmp(argv[1],"/"))return 2;
 signal(SIGALRM,timeout);alarm(30);fflush(NULL);child=fork();if(child<0)return 2;
 if(!child){
  uint32_t command=1;uint64_t domain=0;size_t size=sizeof(domain);struct rlimit core={0,0};
  if(setrlimit(RLIMIT_CORE,&core)||setsid()<0||chroot(argv[1])||chdir("/")||sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command))||!domain)_exit(120);
  if(argc==3&&(setgid(65534)||setuid(65534)))_exit(121);
  char *args[]={"/usr/bin/signal-pstate-probe",NULL},*env[]={"PATH=/usr/bin",NULL};execve(args[0],args,env);perror("SIGNAL_PSTATE_EXEC");_exit(122);
 }
 int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);
 alarm(0);child=0;printf("SIGNAL_PSTATE_NATIVE_RESULT status=%d timeout=%d\n",status,expired);
 return got<0||expired||!WIFEXITED(status)||WEXITSTATUS(status)?1:0;
}
