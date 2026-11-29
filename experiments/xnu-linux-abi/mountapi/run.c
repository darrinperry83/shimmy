/* Diagnostic only: mount API probe in the full installer root.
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
#include <poll.h>
static pid_t child;
static volatile sig_atomic_t expired;
static void timeout(int signal){(void)signal;expired=1;if(child>0)kill(-child,SIGKILL);static const char message[]="TTY_SESSION_TIMEOUT\n";write(2,message,sizeof(message)-1);}
/* Disposable native diagnostic cleanup only. This does not implement Linux
 * namespace/domain mount lifetime. Never unmount the root or unrelated mounts. */
static int cleanup_mounts(const char *root){
 static const char *targets[]={"/sys/fs/cgroup","/dev/pts","/dev/shm","/run","/tmp","/sys","/proc","/dev"};
 for(size_t i=0;i<sizeof(targets)/sizeof(targets[0]);i++){
  char path[PATH_MAX];if(snprintf(path,sizeof(path),"%s%s",root,targets[i])>=(int)sizeof(path))return -1;
  struct statfs fs;if(statfs(path,&fs)){if(errno==ENOENT)continue;perror("TTY_SESSION_STATFS_ERROR");return -1;}
  if(strcmp(fs.f_fstypename,"rdprocfs")&&strcmp(fs.f_fstypename,"tmpfs")&&strcmp(fs.f_fstypename,"rdsysfs")&&strcmp(fs.f_fstypename,"rddevfs")&&strcmp(fs.f_fstypename,"rddevpts"))continue;
  char parent[PATH_MAX];strlcpy(parent,path,sizeof(parent));char *slash=strrchr(parent,'/');if(!slash)return -1;*slash=0;
  struct statfs above;if(statfs(parent,&above)){perror("TTY_SESSION_PARENT_STATFS_ERROR");return -1;}
  /* /sys/fs/cgroup can be an ordinary directory on sysfs. Only unmount
   * an actual filesystem boundary, rather than the containing filesystem. */
  if(!memcmp(&fs.f_fsid,&above.f_fsid,sizeof(fs.f_fsid)))continue;
  printf("TTY_SESSION_RUNTIME_MOUNT path=%s type=%s fsid=%d:%d flags=%x\n",targets[i],fs.f_fstypename,fs.f_fsid.val[0],fs.f_fsid.val[1],fs.f_flags);
  if(unmount(path,MNT_FORCE)){perror("TTY_SESSION_UNMOUNT_ERROR");return -1;}
 }
 return 0;
}
int main(int argc,char **argv){
 if(argc!=2||geteuid()!=0)return 2;
 char root[PATH_MAX];if(!realpath(argv[1],root)||!strcmp(root,"/"))return 2;
 int ready[2],answer[2];if(pipe(ready)||pipe(answer))return 2;
 signal(SIGALRM,timeout);alarm(20);fflush(NULL);pid_t parent=getpid();child=fork();if(child<0)return 2;
 if(!child){
  close(ready[0]);close(answer[1]);
  if(dup2(ready[1],30)<0||dup2(answer[0],31)<0)return 2;
  close(ready[1]);close(answer[0]);
  uint32_t command=1;uint64_t key=0;size_t size=sizeof(key);struct rlimit core={0,0};
  if(setrlimit(RLIMIT_CORE,&core)||setsid()<0||chroot(argv[1])||chdir("/")||
     sysctlbyname("kern.rdxnu_linux_domain",&key,&size,&command,sizeof(command))||!key){perror("TTY_SESSION_SETUP_ERROR");_exit(120);}
  char *args[]={"/usr/bin/mountapi-probe","native-observer",NULL},*env[]={NULL};execve(args[0],args,env);perror("TTY_SESSION_EXEC_ERROR");_exit(121);
 }
 close(ready[1]);close(answer[0]);
 struct pollfd observe={.fd=ready[0],.events=POLLIN};
 char request,result='n';
 if(poll(&observe,1,6500)==1&&read(ready[0],&request,1)==1&&request=='r'){
  char path[PATH_MAX],tmp[PATH_MAX],hidden[PATH_MAX];
  struct statfs view,base;
  if(snprintf(path,sizeof(path),"%s/tmp/view-private",root)<(int)sizeof(path)&&
     snprintf(hidden,sizeof(hidden),"%s/tmp/view-private/secret",root)<(int)sizeof(hidden)&&
     snprintf(tmp,sizeof(tmp),"%s/tmp",root)<(int)sizeof(tmp)&&
     statfs(path,&view)==0&&statfs(tmp,&base)==0&&
     !memcmp(&view.f_fsid,&base.f_fsid,sizeof(base.f_fsid))&&access(hidden,F_OK)==-1&&errno==ENOENT){
   puts("NATIVE_PRIVATE_MOUNT_HIDDEN_PASS");result='y';
  }
  (void)write(answer[1],&result,1);
 }
 close(ready[0]);close(answer[1]);
 int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);
 alarm(0);child=0;if(got<0||getpid()!=parent)return 1;
 if(cleanup_mounts(root))return 1;
 puts("TTY_SESSION_MOUNT_CLEANUP_PASS");
 printf("XNU_TTY_SESSION_ATTEMPT status=%d exited=%d code=%d signal=%d\n",status,WIFEXITED(status)!=0,WIFEXITED(status)?WEXITSTATUS(status):-1,WIFSIGNALED(status)?WTERMSIG(status):0);
 return expired?124:(!WIFEXITED(status)||WEXITSTATUS(status)?1:0);
}
