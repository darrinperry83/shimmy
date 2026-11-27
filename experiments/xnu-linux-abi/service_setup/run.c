#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/proc.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
static pid_t child;static volatile sig_atomic_t expired;
static void timeout(int sig){(void)sig;expired=1;if(child>0)kill(-child,SIGKILL);}
int main(int argc,char **argv){
 if((argc!=2&&argc!=3)||geteuid()!=0||!strcmp(argv[1],"/"))return 2;
 int ready[2],ack[2];if(pipe(ready)||pipe(ack))return 2;
 signal(SIGALRM,timeout);alarm(30);fflush(NULL);child=fork();if(child<0)return 2;
 if(!child){
  if(dup2(ready[1],198)<0||dup2(ack[0],199)<0)_exit(119);
  close(ready[0]);close(ready[1]);close(ack[0]);close(ack[1]);
  uint32_t command=1;uint64_t domain=0;size_t size=sizeof(domain);
  struct rlimit core={0,0},memlock={65536,65536};
  if(setrlimit(RLIMIT_CORE,&core)||setrlimit(RLIMIT_MEMLOCK,&memlock)||setsid()<0||chroot(argv[1])||chdir("/")||sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command))||!domain)_exit(120);
  if(argc==3&&(setgid(65534)||setuid(65534)))_exit(121);
  int vfork_enabled=0;size_t flag_size=sizeof(vfork_enabled);
  if(sysctlbyname("kern.rdxnu_linux_vfork",&vfork_enabled,&flag_size,NULL,0))_exit(123);
  char *args[]={"/usr/bin/service-setup-probe","--native",vfork_enabled?"--vfork":NULL,NULL},*env[]={"PATH=/usr/bin",NULL};execve(args[0],args,env);perror("SERVICE_SETUP_EXEC");_exit(122);
 }
 close(ready[1]);close(ack[0]);char byte=0;ssize_t n=read(ready[0],&byte,1);
 int mib[]={CTL_KERN,KERN_PROC,KERN_PROC_PID,child};struct kinfo_proc info={};size_t size=sizeof(info);
 int checked=n==1&&byte=='R'&&!sysctl(mib,4,&info,&size,NULL,0)&&size==sizeof(info);
 if(checked&&argc==2)checked=info.kp_eproc.e_ucred.cr_ngroups==4&&info.kp_eproc.e_ucred.cr_groups[0]==0&&info.kp_eproc.e_ucred.cr_groups[1]==30012&&info.kp_eproc.e_ucred.cr_groups[2]==30012&&info.kp_eproc.e_ucred.cr_groups[3]==30013;
 if(checked&&argc==3)checked=info.kp_eproc.e_ucred.cr_groups[0]==65534;
 if(checked){puts("NATIVE_SERVICE_GROUP_CREDENTIALS_PASS");if(write(ack[1],"Y",1)!=1)checked=0;}
 else if(child>0)kill(-child,SIGKILL);
 close(ready[0]);close(ack[1]);int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);
 alarm(0);child=0;printf("SERVICE_SETUP_NATIVE_RESULT status=%d timeout=%d native_credentials=%d\n",status,expired,checked);
 return got<0||expired||!checked||!WIFEXITED(status)||WEXITSTATUS(status)?1:0;
}
