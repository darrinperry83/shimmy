/* VM-only supervisor for the unchanged, Arch-linked libmount fixture. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/mount.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
static pid_t child;
static void timeout(int sig){(void)sig;if(child>0)kill(-child,SIGKILL);_exit(124);}
int main(int argc,char **argv)
{
    int hv=0;size_t bytes=sizeof(hv);struct utsname name;
    const char prefix[]="/Library/RDXNU-P0/libmount-fixture-";
    if(argc!=3||geteuid()||sysctlbyname("kern.hv_vmm_present",&hv,&bytes,NULL,0)||hv!=1||
       uname(&name)||!strstr(name.version,"ARM64_VMAPPLE")||strncmp(argv[1],prefix,sizeof(prefix)-1))return 2;
    if(strcmp(argv[2],"kernel")&&strcmp(argv[2],"nested")&&strcmp(argv[2],"system")&&strcmp(argv[2],"filesystem"))return 2;
    for(const char *p=argv[1]+sizeof(prefix)-1;*p;p++)if(!strchr("0123456789abcdef",*p))return 2;
    if(strlen(argv[1]+sizeof(prefix)-1)!=16)return 2;
    struct statfs base;if(statfs(argv[1],&base)||strcmp(base.f_fstypename,"apfs"))return 2;
    signal(SIGALRM,timeout);alarm(20);child=fork();if(child<0)return 2;
    if(!child){
        struct rlimit core={0,0};uint32_t command=1;uint64_t domain=0;size_t size=sizeof(domain);
        if(setsid()<0||setrlimit(RLIMIT_CORE,&core)||chroot(argv[1])||chdir("/")||
           sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command))||!domain)_exit(120);
        char *args[]={!strcmp(argv[2],"filesystem")?"/usr/bin/filesystem-probe":"/usr/bin/libmount-probe",argv[2],NULL},*env[]={NULL};execve(args[0],args,env);_exit(121);
    }
    int status=-1;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;alarm(0);
    static const struct {const char *path,*type;} paths[]={{"/tmp/childmnt","tmpfs"},{"/run","tmpfs"},{"/proc","rdprocfs"}};
    for(unsigned i=0;i<sizeof(paths)/sizeof(paths[0]);i++){
        char path[1024];snprintf(path,sizeof(path),"%s%s",argv[1],paths[i].path);struct statfs fs;
        if(statfs(path,&fs)){if(errno==ENOENT)continue;return 3;}
        if(!memcmp(&fs.f_fsid,&base.f_fsid,sizeof(fs.f_fsid)))continue;
        if(strcmp(fs.f_fstypename,paths[i].type)||unmount(path,MNT_FORCE))return 3;
    }
    printf("LIBMOUNT_NATIVE_CHILD_STATUS=%d\n",status);
    return WIFEXITED(status)&&WEXITSTATUS(status)==0?0:1;
}
