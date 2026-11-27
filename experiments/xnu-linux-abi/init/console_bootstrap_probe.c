/* Native bootstrap contract: select an open console without owning its session. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <signal.h>
#define CHECK(e) do{if(!(e)){dprintf(2,"CONSOLE_BOOTSTRAP_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
static int domain(uint32_t command,uint64_t *id){size_t bytes=sizeof(*id);return sysctlbyname("kern.rdxnu_linux_domain",id,&bytes,command?&command:NULL,command?sizeof(command):0);}
static int waited(pid_t child){int status=0;pid_t got;do{got=waitpid(child,&status,0);}while(got<0&&errno==EINTR);return got==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0;}
static int run_case(int input,int mode){
 CHECK(setsid()>0&&dup2(input,0)==0);uint64_t id=0;
 CHECK(domain(0,&id)==0&&!id);
 if(mode==1)CHECK(setgid(65534)==0&&setuid(65534)==0);
 if(mode!=0){errno=0;CHECK(domain(2,&id)==-1&&errno==(mode==1?EPERM:mode==3?ENOTSUP:mode==4?ENODEV:ENOTTY));CHECK(domain(0,&id)==0&&!id);return 0;}
 int tty=open("/dev/tty",O_RDONLY|O_NOCTTY);CHECK(tty<0);
 CHECK(domain(2,&id)==0&&id>0);
 tty=open("/dev/tty",O_RDONLY|O_NOCTTY);CHECK(tty<0);
 pid_t getty=fork();CHECK(getty>=0);
 if(!getty){if(setsid()<0||ioctl(0,TIOCSCTTY,0))_exit(202);int current=open("/dev/tty",O_RDWR|O_NOCTTY);if(current<0)_exit(203);close(current);_exit(0);}
 CHECK(waited(getty));
 CHECK(domain(0,&id)==0&&id>0);return 0;
}
int main(void){
 CHECK(geteuid()==0);alarm(15);struct rlimit core={0,0};CHECK(setrlimit(RLIMIT_CORE,&core)==0);
 int master=posix_openpt(O_RDWR|O_NOCTTY);CHECK(master>=0&&grantpt(master)==0&&unlockpt(master)==0);
 char *name=ptsname(master);CHECK(name);int slave=open(name,O_RDWR|O_NOCTTY),readonly=open(name,O_RDONLY|O_NOCTTY),null=open("/dev/null",O_RDWR),pipes[2];
 CHECK(slave>=0&&readonly>=0&&null>=0&&pipe(pipes)==0);
 char temporary[]="/var/tmp/rdxnu-console-input-XXXXXX";int regular=mkstemp(temporary);CHECK(regular>=0&&unlink(temporary)==0);
 int inputs[]={slave,slave,readonly,null,pipes[0],regular};
 for(unsigned i=0;i<sizeof(inputs)/sizeof(inputs[0]);i++){
  pid_t child=fork();CHECK(child>=0);if(!child)_exit(run_case(inputs[i],i==0?0:i==1?1:i==4?3:i==3?4:2));
  CHECK(waited(child));printf("CONSOLE_BOOTSTRAP_CASE %u PASS\n",i);
 }
 CHECK(close(slave)==0&&close(readonly)==0&&close(null)==0&&close(pipes[0])==0&&close(pipes[1])==0&&close(master)==0);
 puts("NATIVE_CONSOLE_BOOTSTRAP_PASS");return 0;
}
