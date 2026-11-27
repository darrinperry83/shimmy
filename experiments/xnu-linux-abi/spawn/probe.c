#define _GNU_SOURCE
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
int main(int argc,char **argv)
{
 if(argc==2&&!strcmp(argv[1],"child"))return 37;
 pid_t child;char *args[]={argv[0],"child",NULL},*env[]={NULL};
 int error=posix_spawn(&child,argv[0],NULL,NULL,args,env);
 if(error){printf("SPAWN_ERROR=%d\n",error);return 1;}
 int status;if(waitpid(child,&status,0)!=child||!WIFEXITED(status)||WEXITSTATUS(status)!=37)return 2;
 puts("LINUX_POSIX_SPAWN_PASS");return 0;
}
