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
 if((argc!=2&&argc!=3)||geteuid())return 2;
 register long x0 __asm__("x0")=0x12345678;
 register long x3 __asm__("x3")=0;
 register long x8 __asm__("x8")=113;
 register long x16 __asm__("x16")=0x80000000UL;
 __asm__ volatile("svc #0x80":"+r"(x0):"r"(x3),"r"(x8),"r"(x16):"memory","cc");
 if(x0!=0x12345678)return 9;
 puts("NATIVE_PLATFORM_ENTRY_CONTROL_PASS");fflush(stdout);
 signal(SIGALRM,timeout);child=fork();if(child<0)return 2;
 if(!child){struct rlimit core={0,0};if(setsid()<0||setrlimit(RLIMIT_CORE,&core))return 3;
  unsigned command=1;unsigned long key;size_t size=sizeof(key);
  if(sysctlbyname("kern.rdxnu_linux_domain",&key,&size,&command,sizeof(command)))return 4;
  if(chroot(argv[1])||chdir("/"))return 5;
  if(argc==3&&(setgid(65534)||setuid(65534)))return 10;
  char *args[]={"/usr/bin/entry-probe",NULL},*env[]={NULL};execve(args[0],args,env);perror("exec");return 6;
 }
 alarm(20);int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 7;alarm(0);
 printf("ENTRY_CHILD_STATUS=%d\n",status);return WIFEXITED(status)?WEXITSTATUS(status):8;
}
