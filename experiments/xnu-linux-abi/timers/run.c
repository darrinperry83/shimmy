/* Root supervisor changes only the test VM's clock, then restores its offset. */
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <sys/resource.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
static pid_t child;
static int saved;
static volatile sig_atomic_t expired;
static struct timespec initial_wall,initial_mono;
static void restore(void)
{
 if(!saved)return;
 struct timespec now;if(clock_gettime(CLOCK_MONOTONIC,&now))return;
 struct timeval t={initial_wall.tv_sec+now.tv_sec-initial_mono.tv_sec,
  (int)((initial_wall.tv_nsec+now.tv_nsec-initial_mono.tv_nsec)/1000)};
 while(t.tv_usec<0){t.tv_sec--;t.tv_usec+=1000000;}
 while(t.tv_usec>=1000000){t.tv_sec++;t.tv_usec-=1000000;}
 if(settimeofday(&t,NULL))perror("TIMER_CLOCK_RESTORE");else saved=0;
}
static void timeout(int sig){(void)sig;expired=1;if(child>0)kill(child,SIGKILL);}
int main(int argc,char **argv)
{
 if(argc!=2||geteuid())return 2;
#ifdef __APPLE__
 int vm=0;size_t size=sizeof(vm);char version[1024];size_t bytes=sizeof(version);
 if(sysctlbyname("kern.hv_vmm_present",&vm,&size,NULL,0)||vm!=1||sysctlbyname("kern.version",version,&bytes,NULL,0)||!memchr(version,0,sizeof(version))||!strstr(version,"ARM64_VMAPPLE"))return 78;
#else
 if(access("/.dockerenv",F_OK))return 78;
#endif
 if(clock_gettime(CLOCK_REALTIME,&initial_wall)||clock_gettime(CLOCK_MONOTONIC,&initial_mono))return 2;
 atexit(restore);struct sigaction action={0};action.sa_handler=timeout;sigemptyset(&action.sa_mask);if(sigaction(SIGALRM,&action,NULL))return 2;alarm(15);
 int output[2];if(pipe(output))return 2;child=fork();if(child<0)return 2;
 if(!child){struct rlimit limit={0,0};if(setrlimit(RLIMIT_CORE,&limit))_exit(120);
  close(output[0]);if(dup2(output[1],1)<0)_exit(120);if(output[1]>2)close(output[1]);
  char *args[]={argv[1],NULL},*env[]={NULL};execve(argv[1],args,env);_exit(121);}
 close(output[1]);char buffer[4096]={0};size_t used=0;unsigned changes=0;
 const char *waits[]={"REALTIME_CANCEL_WAIT\n","REALTIME_CANCEL_AGAIN_WAIT\n"};
 while(used<sizeof(buffer)-1){ssize_t n=read(output[0],buffer+used,sizeof(buffer)-1-used);if(n<0&&errno==EINTR){if(expired)break;continue;}if(n<=0)break;used+=(size_t)n;
  if(changes<2&&strstr(buffer,waits[changes])){usleep(200000);struct timeval now;
   if(gettimeofday(&now,NULL))return 2;
   now.tv_sec++;
   saved=1;if(settimeofday(&now,NULL)){perror("TIMER_CLOCK_CHANGE");kill(child,SIGKILL);return 1;}changes++;}}
 close(output[0]);int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;
 restore();alarm(0);printf("REALTIME_TIMER_NATIVE_RESULT status=%d changes=%u\n%s",status,changes,buffer);
 if(expired||saved||!WIFEXITED(status)||WEXITSTATUS(status)||changes!=2||!strstr(buffer,"LINUX_REALTIME_TIMERFD_PASS\n"))return 1;
 puts("NATIVE_REALTIME_TIMER_CONTROL_PASS");return 0;
}
