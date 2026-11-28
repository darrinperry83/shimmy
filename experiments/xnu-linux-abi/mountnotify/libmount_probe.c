/* Original Arch libmount monitor, including the nesting used by systemd. */
#define _GNU_SOURCE
#include <libmount/libmount.h>
#include <sys/mount.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
static struct libmnt_monitor *monitor;
static int outer=-1;
#define CHECK(stage, condition) do { if(!(condition)){fprintf(stderr,"LIBMOUNT_CHECK %s errno=%d\n",stage,errno);goto done;} }while(0)
static int event(void)
{
    if(outer<0)return mnt_monitor_wait(monitor,1000)==1?0:-1;
    struct epoll_event e={0};int n=epoll_wait(outer,&e,1,1000);
    return n==1&&(e.events&EPOLLIN)&&e.data.u64==0x314159?0:-1;
}
int main(int argc,char **argv)
{
    int result=1,proc_mounted=0,run_mounted=0;
    int nested=argc==2&&strcmp(argv[1],"kernel")!=0;
    int userspace=argc==2&&!strcmp(argv[1],"system");
    setvbuf(stdout,NULL,_IONBF,0);
    CHECK("arguments",argc==2&&(!strcmp(argv[1],"kernel")||!strcmp(argv[1],"nested")||userspace));
    CHECK("proc mount",mount("proc","/proc","proc",0,NULL)==0);proc_mounted=1;
    CHECK("run mount",mount("tmpfs","/run","tmpfs",MS_NOSUID|MS_NODEV,"mode=0755,size=8m")==0);run_mounted=1;
    CHECK("target directory",mkdir("/tmp/childmnt",0755)==0);
    mnt_init_debug(0);
    monitor=mnt_new_monitor();CHECK("new monitor",monitor!=NULL);
    int rc=mnt_monitor_enable_kernel(monitor,1);printf("LIBMOUNT_ENABLE_KERNEL=%d\n",rc);CHECK("enable kernel",rc==0);
    if(userspace){rc=mnt_monitor_enable_userspace(monitor,1,NULL);printf("LIBMOUNT_ENABLE_USERSPACE=%d\n",rc);CHECK("enable userspace",rc==0);}
    int fd=mnt_monitor_get_fd(monitor);printf("LIBMOUNT_GET_FD=%d\n",fd);CHECK("get fd",fd>=0);
    if(nested){
        outer=epoll_create1(EPOLL_CLOEXEC);CHECK("outer epoll",outer>=0);
        struct epoll_event e={.events=EPOLLIN,.data.u64=0x314159};
        rc=epoll_ctl(outer,EPOLL_CTL_ADD,fd,&e);printf("LIBMOUNT_NESTED_ADD=%d errno=%d\n",rc,rc?errno:0);CHECK("nested add",rc==0);
    }
    pid_t child=fork();CHECK("fork",child>=0);
    if(!child)_exit(mount("tmpfs","/tmp/childmnt","tmpfs",MS_NOSUID|MS_NODEV,"mode=1777,size=8m")?2:0);
    int status=-1;CHECK("child mount",waitpid(child,&status,0)==child&&status==0);
    CHECK("publication event",event()==0);
    const char *path=NULL;int type=0;
    CHECK("publication record",mnt_monitor_next_change(monitor,&path,&type)==0&&path&&!strcmp(path,"/proc/self/mountinfo"));
    CHECK("publication drained",mnt_monitor_next_change(monitor,NULL,NULL)==1);
    CHECK("unmount",umount2("/tmp/childmnt",0)==0);
    CHECK("unmount event",event()==0);
    CHECK("unmount record",mnt_monitor_next_change(monitor,&path,&type)==0&&path&&!strcmp(path,"/proc/self/mountinfo"));
    CHECK("unmount drained",mnt_monitor_next_change(monitor,NULL,NULL)==1);
    printf("LINUX_ORIGINAL_LIBMOUNT_MONITOR_PASS mode=%s\n",argv[1]);result=0;
done:
    if(outer>=0)close(outer);
    if(monitor)mnt_unref_monitor(monitor);
    /* A failed assertion may leave the real child mount behind. */
    (void)umount2("/tmp/childmnt",0);(void)rmdir("/tmp/childmnt");
    if(run_mounted&&umount2("/run",0)){perror("run cleanup");result=3;}
    if(proc_mounted&&umount2("/proc",0)){perror("proc cleanup");result=3;}
    return result;
}
