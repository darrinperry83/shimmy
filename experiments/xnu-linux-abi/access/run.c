/* Native parent seeds real permissions and retains original credentials. */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
static pid_t child;
static void timeout(int sig){(void)sig;if(child>0)kill(child,SIGKILL);_exit(124);}
static int seed(int dir,const char *name,mode_t mode)
{int fd=openat(dir,name,O_CREAT|O_EXCL|O_WRONLY,0600);if(fd<0)return -1;int error=fchmod(fd,mode);close(fd);return error;}
int main(int argc,char **argv)
{
 if(argc!=2||geteuid())return 2;
 char executable[PATH_MAX];if(!realpath(argv[1],executable))return 2;
 char directory[]="/var/tmp/rdxnu-access-XXXXXX";if(!mkdtemp(directory)||chmod(directory,0755))return 2;
 int dir=open(directory,O_RDONLY|O_DIRECTORY);if(dir<0)return 2;
 if(seed(dir,"secret",0000)||seed(dir,"durable",0600)||seed(dir,"executable",0111)||mkdirat(dir,"blocked",0700)||seed(dir,"blocked/leaf",0000)||symlinkat("missing",dir,"dangling"))return 2;
#ifdef __APPLE__
 /* Darwin's native root-access behavior must remain unchanged. */
 errno=0;int access_result=faccessat(dir,"secret",X_OK,AT_EACCESS),access_error=errno;printf("DARWIN_ACCESS_RESULT=%d errno=%d\n",access_result,access_error);
 if(access_result!=-1||access_error!=EPERM)return 2;
#else
 errno=0;if(faccessat(dir,"secret",X_OK,AT_EACCESS)!=-1||errno!=EACCES)return 2;
#endif
 signal(SIGALRM,timeout);alarm(15);child=fork();if(child<0)return 2;
 if(!child){struct rlimit limit={0,0};if(setrlimit(RLIMIT_CORE,&limit)||fchdir(dir)||dup2(dir,3)<0)_exit(120);
  if(dir>3)close(dir);
  if(setgroups(0,NULL)||setgid(65534)||setreuid(65534,0))_exit(121);
  char *args[]={executable,NULL},*env[]={NULL};execve(executable,args,env);_exit(122);}
 int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;alarm(0);
 const char *names[]={"secret","durable","executable","blocked/leaf","dangling","fifo","node-file","node-socket"};for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)unlinkat(dir,names[i],0);
 unlinkat(dir,"blocked",AT_REMOVEDIR);close(dir);rmdir(directory);
 printf("ACCESS_NATIVE_RESULT status=%d\n",status);if(!WIFEXITED(status)||WEXITSTATUS(status)||getuid()||geteuid())return 1;
 puts("NATIVE_ACCESS_CONTROL_PASS");return 0;
}
