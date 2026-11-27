#define _GNU_SOURCE
#include <spawn.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
int main(int argc,char **argv)
{
 if(argc==2&&!strcmp(argv[1],"child"))return 37;
 int mounted=access("/proc/self/fd",F_OK)!=0;
 if(mounted&&mount("proc","/proc","proc",0,NULL)){perror("spawn proc mount");return 3;}
 int fd=open(argv[0],O_PATH|O_CLOEXEC);if(fd<0)return 4;
 char path[80];snprintf(path,sizeof(path),"/proc/self/fd/%d",fd);
 int result=0;
 for(int mode=0;mode<3;mode++){
  pid_t child;char *args[]={argv[0],"child",NULL},*env[]={NULL};
  posix_spawnattr_t attr;sigset_t mask;sigfillset(&mask);
  if(posix_spawnattr_init(&attr)||posix_spawnattr_setsigmask(&attr,&mask)||
     posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSIGMASK)){result=5;break;}
  fprintf(stderr,"SPAWN_BEGIN mode=%d\n",mode);
  int error=posix_spawn(&child,mode==2?path:argv[0],NULL,mode?&attr:NULL,args,env);
  posix_spawnattr_destroy(&attr);
  if(error){printf("SPAWN_MODE=%d ERROR=%d\n",mode,error);result=1;break;}
  int status;if(waitpid(child,&status,0)!=child||!WIFEXITED(status)||WEXITSTATUS(status)!=37){result=2;break;}
  fprintf(stderr,"SPAWN_END mode=%d\n",mode);
 }
 close(fd);if(mounted&&umount("/proc"))return 6;
 if(result)return result;
 puts("LINUX_POSIX_SPAWN_PASS");return 0;
}
