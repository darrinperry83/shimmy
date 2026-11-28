/* Native supervisor: the disposable, verified Arch root is supplied by the
 * guarded host runner. Keep its root credentials independent of the probe. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
static pid_t child;static volatile sig_atomic_t expired;
static void timeout(int sig){(void)sig;expired=1;if(child>0)kill(-child,SIGKILL);}
int main(int argc,char **argv)
{
 if(argc!=2||geteuid()!=0||!strcmp(argv[1],"/"))return 2;
 signal(SIGALRM,timeout);alarm(20);fflush(NULL);child=fork();if(child<0)return 2;
 if(!child){
  uint32_t command=1;uint64_t domain=0;size_t size=sizeof(domain);struct rlimit core={0,0};
  if(setrlimit(RLIMIT_CORE,&core)||setsid()<0||chroot(argv[1])||chdir("/")||
     sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command))||!domain)_exit(120);
  int enabled=0;size=sizeof(enabled);if(sysctlbyname("kern.rdxnu_linux_vfork",&enabled,&size,NULL,0))_exit(121);
  char *args[]={"/usr/bin/identity-probe","--native",enabled?"--vfork":NULL,NULL};
  char *env[]={"PATH=/usr/bin",NULL};execve(args[0],args,env);perror("IDENTITY_EXEC");_exit(122);
 }
 int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);
 alarm(0);child=0;printf("IDENTITY_NATIVE_RESULT status=%d timeout=%d\n",status,expired);
 return got<0||expired||!WIFEXITED(status)||WEXITSTATUS(status)?1:0;
}
