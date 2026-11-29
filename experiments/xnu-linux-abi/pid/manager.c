/* Diagnostic only: original systemd as domain PID 1 in the existing small root.
 * A captured failure/timeout is not a unit boot or installer pass. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/mount.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <stdbool.h>
static pid_t child;
static volatile sig_atomic_t expired;
#ifdef RD_EXERCISE_LOGIN
#include "../service_setup/login_exercise.h"
#endif
static int drain_console(int fd){
 char text[4096];ssize_t got;
 while((got=read(fd,text,sizeof(text)))>0){
#ifdef RD_EXERCISE_LOGIN
  rd_login_observe(text,(size_t)got);
#endif
  ssize_t at=0;while(at<got){ssize_t n=write(1,text+at,(size_t)(got-at));if(n<0&&errno==EINTR)continue;if(n<=0)return -1;at+=n;}}
 return got==0||errno==EAGAIN||errno==EWOULDBLOCK||errno==EIO?0:-1;
}
static void timeout(int signal){(void)signal;expired=1;if(child>0)kill(-child,SIGKILL);static const char message[]="PID1_MANAGER_TIMEOUT\n";write(2,message,sizeof(message)-1);}
static int wait_for_private_mount_cleanup(void){
 for(unsigned attempt=0;attempt<60;attempt++){
  uint64_t pending=0;size_t size=sizeof(pending);
  if(sysctlbyname("kern.rdxnu_mount_cleanup_pending",&pending,&size,NULL,0))return -1;
  if(!pending)return 0;
  usleep(100000);
 }
 errno=EBUSY;return -1;
}
/* Disposable native diagnostic cleanup only. This does not implement Linux
 * namespace/domain mount lifetime. Never unmount the root or unrelated mounts. */
static int cleanup_mounts(const char *root){
 static const char *targets[]={"/sys/fs/cgroup","/dev/pts","/dev/shm","/run","/tmp","/sys","/proc","/dev"};
 for(size_t i=0;i<sizeof(targets)/sizeof(targets[0]);i++){
  char path[PATH_MAX];if(snprintf(path,sizeof(path),"%s%s",root,targets[i])>=(int)sizeof(path))return -1;
  unsigned layer;for(layer=0;layer<32;layer++){
  struct statfs fs;if(statfs(path,&fs)){if(errno==ENOENT)break;perror("PID1_MANAGER_STATFS_ERROR");return -1;}
  if(strcmp(fs.f_fstypename,"rdprocfs")&&strcmp(fs.f_fstypename,"tmpfs")&&strcmp(fs.f_fstypename,"rdsysfs")&&strcmp(fs.f_fstypename,"rddevfs")&&strcmp(fs.f_fstypename,"rddevpts")&&strcmp(fs.f_fstypename,"rdcgroup"))break;
  char parent[PATH_MAX];strlcpy(parent,path,sizeof(parent));char *slash=strrchr(parent,'/');if(!slash)return -1;*slash=0;
  struct statfs above;if(statfs(parent,&above)){perror("PID1_MANAGER_PARENT_STATFS_ERROR");return -1;}
  /* /sys/fs/cgroup can be an ordinary directory on sysfs. Only unmount
   * an actual filesystem boundary, rather than the containing filesystem. */
  if(!memcmp(&fs.f_fsid,&above.f_fsid,sizeof(fs.f_fsid)))break;
  printf("PID1_MANAGER_RUNTIME_MOUNT path=%s type=%s fsid=%d:%d flags=%x\n",targets[i],fs.f_fstypename,fs.f_fsid.val[0],fs.f_fsid.val[1],fs.f_flags);
  if(unmount(path,MNT_FORCE)){perror("PID1_MANAGER_UNMOUNT_ERROR");return -1;}
  }
  if(layer==32){fputs("RUNTIME_MOUNT_STACK_LIMIT\n",stderr);return -1;}
 }
 return 0;
}
int main(int argc,char **argv){
 if((argc<2||argc>5)||geteuid()!=0)return 2;
 bool capture=argc>=3&&!strcmp(argv[2],"console");if(argc>=3&&!capture)return 2;
 const char *receipt=argc==5?argv[4]:NULL;
#ifdef RD_EXERCISE_LOGIN
 if(!capture)return 2;
#endif
 int master=-1,slave=-1;
 if(capture){master=posix_openpt(O_RDWR|O_NOCTTY);if(master<0||grantpt(master)||unlockpt(master))return 2;
  char *name=ptsname(master);if(!name||(slave=open(name,O_RDWR|O_NOCTTY))<0||fcntl(master,F_SETFL,O_NONBLOCK))return 2;}
 char root[PATH_MAX];if(!realpath(argv[1],root)||!strcmp(root,"/"))return 2;
 signal(SIGALRM,timeout);
#ifdef RD_EXERCISE_LOGIN
 alarm(45);
#else
 alarm(receipt?35:20);
#endif
 fflush(NULL);pid_t parent=getpid();child=fork();if(child<0)return 2;
 if(!child){
  uint32_t command=capture?2:1;uint64_t key=0;size_t size=sizeof(key);struct rlimit core={0,0};
  if(setrlimit(RLIMIT_CORE,&core)||setsid()<0)_exit(120);
  if(capture){close(master);if(dup2(slave,0)<0||dup2(slave,1)<0||dup2(slave,2)<0)_exit(120);if(slave>2)close(slave);}
  if(chroot(argv[1])||chdir("/")||
     sysctlbyname("kern.rdxnu_linux_domain",&key,&size,&command,sizeof(command))||!key){perror("PID1_MANAGER_SETUP_ERROR");_exit(120);}
  if(argc>=4&&sysctlbyname("kern.rdxnu_linux_cmdline",NULL,NULL,argv[3],strlen(argv[3])+1)){perror("PID1_MANAGER_CMDLINE_ERROR");_exit(120);}
  char *args[]={"/usr/bin/pid-probe","manager",NULL},*env[]={NULL};execve(args[0],args,env);perror("PID1_MANAGER_EXEC_ERROR");_exit(121);
 }
 int status=0;pid_t got;bool complete=false;
 if(capture){close(slave);for(;;){
   if(drain_console(master))goto capture_error;
#ifdef RD_EXERCISE_LOGIN
   if(rd_login_progress(master))goto capture_error;
#endif
   got=waitpid(child,&status,WNOHANG);if(got==child)break;if(got<0&&errno!=EINTR)goto capture_error;
   if(receipt&&!complete&&access(receipt,F_OK)==0){
    complete=true;
    if(kill(child,SIGKILL)<0&&errno!=ESRCH)goto capture_error;
   }
   struct pollfd event={.fd=master,.events=POLLIN};if(poll(&event,1,100)<0&&errno!=EINTR)goto capture_error;
  }}else do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);
 alarm(0);child=0;if(got<0||getpid()!=parent)return 1;
 if(receipt&&wait_for_private_mount_cleanup()){
  perror("PID1_MANAGER_PRIVATE_MOUNT_CLEANUP_ERROR");return 1;
 }
 if(cleanup_mounts(root))return 1;
 if(capture){if(drain_console(master)){perror("PID1_MANAGER_FINAL_DRAIN_ERROR");return 1;}close(master);puts("PID1_MANAGER_NATIVE_CONSOLE_CAPTURE_PASS");}
 puts("PID1_MANAGER_MOUNT_CLEANUP_PASS");
 printf("XNU_PID1_MANAGER_ATTEMPT status=%d exited=%d code=%d signal=%d\n",status,WIFEXITED(status)!=0,WIFEXITED(status)?WEXITSTATUS(status):-1,WIFSIGNALED(status)?WTERMSIG(status):0);
#ifdef RD_EXERCISE_LOGIN
 printf("SYSTEMD_LOGIN_EXERCISE sessions=%u first_pid=%d second_pid=%d first_output=%d second_output=%d timeout=%d\n",rd_login_sent,rd_login_pid[0],rd_login_pid[1],rd_login_seen[0],rd_login_seen[1],expired);
 if(rd_login_pass()&&!expired){puts("XNU_SYSTEMD_GETTY_LOGIN_RESTART_PASS");return 0;}
 return expired?124:1;
#else
 if(receipt&&!expired&&complete)puts("PID1_MANAGER_TEST_COMPLETE");
 if(receipt&&!expired&&!complete)return 1;
 return expired?124:0;
#endif
 capture_error:
 perror("PID1_MANAGER_CAPTURE_ERROR");
 if(child>0){kill(-child,SIGKILL);while(waitpid(child,&status,0)<0&&errno==EINTR){}child=0;}
 alarm(0);(void)cleanup_mounts(root);if(master>=0)close(master);return expired?124:1;
}
