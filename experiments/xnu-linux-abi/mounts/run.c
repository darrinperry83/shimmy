/* Native parent verifies both cleanup and the native filesystem ABI. */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mount.h>
#include <sys/resource.h>
#ifndef __linux__
#include <sys/sysctl.h>
#include <poll.h>
#else
#include <sys/vfs.h>
#include <sys/sysinfo.h>
#endif
#include <unistd.h>
#include <signal.h>
#include <poll.h>
#include <fcntl.h>
#include <grp.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
static pid_t child;
static char directory[128];
static void cleanmount(const char *name){char path[PATH_MAX];snprintf(path,sizeof(path),"%s/%s",directory,name);
#ifdef __linux__
 (void)umount2(path,MNT_DETACH);
#else
 (void)unmount(path,MNT_FORCE);
#endif
}
static void cleanup(void){if(child>0)kill(-child,SIGKILL);if(*directory){cleanmount("tmp/a b\\c");cleanmount("tmp/renamed/leaf");cleanmount("tmp/tree/leaf");cleanmount("dev/independent");cleanmount("dev/pts");cleanmount("dev/shm");cleanmount("dev");cleanmount("tmp");cleanmount("sys");cleanmount("run");cleanmount("proc");cleanmount("control");}}
static void timeout(int sig){(void)sig;cleanup();_exit(124);}
static int native_control(void){
 char path[PATH_MAX],upper[PATH_MAX],lower[PATH_MAX];snprintf(path,sizeof(path),"%s/control",directory);
 if(mkdir(path,0700))return 1;
 puts("MOUNT_NATIVE_TMPFS_CONTROL_BEGIN");
#ifdef __linux__
 if(mount("tmpfs",path,"tmpfs",MS_NOSUID|MS_NODEV,"size=1m,nr_inodes=64"))return 1;
#else
 struct {uint64_t pages,nodes,options;} args={1048576/(uint64_t)getpagesize(),64,0};
 if(mount("tmpfs",path,MNT_NOSUID|MNT_NODEV,&args)){perror("native tmpfs mount");return 1;}
#endif
 snprintf(upper,sizeof(upper),"%s/control/A",directory);snprintf(lower,sizeof(lower),"%s/control/a",directory);
 int a=open(upper,O_CREAT|O_EXCL|O_RDWR,0600),b=open(lower,O_CREAT|O_EXCL|O_RDWR,0600);
 if(a<0||b<0||write(a,"native",6)!=6||write(b,"control",7)!=7)return 1;
 close(a);close(b);
#ifdef __linux__
 if(umount(path))return 1;
#else
 if(unmount(path,0))return 1;
#endif
 rmdir(path);puts("NATIVE_TMPFS_CONTROL_PASS");return 0;
}
static int permissions(void){
 char root[PATH_MAX],protected[PATH_MAX],peer[PATH_MAX];
 snprintf(root,sizeof(root),"%s/tmp",directory);snprintf(protected,sizeof(protected),"%s/tmp/Case",directory);snprintf(peer,sizeof(peer),"%s/tmp/peer",directory);
 struct stat st;struct statfs fs;if(stat(root,&st)||statfs(root,&fs)){perror("permission root metadata");return 1;}
 if((st.st_mode&07777)!=01777||st.st_uid!=0||st.st_gid!=0){fprintf(stderr,"MOUNT_PERMISSION_ROOT mode=%o uid=%u gid=%u\n",st.st_mode&07777,st.st_uid,st.st_gid);return 1;}
#ifndef __linux__
 if(strcmp(fs.f_fstypename,"tmpfs")){fprintf(stderr,"MOUNT_PERMISSION_FS=%s\n",fs.f_fstypename);return 1;}
#else
 if(fs.f_type!=0x1021994)return 1;
#endif
 pid_t pid=fork();if(pid<0)return 1;
 if(!pid){
  if(setgroups(0,NULL)||setgid(65534)||setuid(65534)){perror("permission peer credentials");_exit(1);}
  int fd=open(protected,O_RDONLY);if(fd>=0||errno!=EACCES){fprintf(stderr,"MOUNT_PERMISSION_READ fd=%d errno=%d\n",fd,errno);_exit(2);}
  /* Native control uses its host ABI: XNU's vnode_authorize_unlink returns
   * EACCES for a sticky-directory denial; Linux's reference returns EPERM. */
#ifdef __linux__
  const int sticky_error=EPERM;
#else
  const int sticky_error=EACCES;
#endif
  if(unlink(protected)!=-1||errno!=sticky_error){perror("permission sticky unlink");_exit(3);}
  fd=open(peer,O_CREAT|O_EXCL|O_WRONLY,0600);if(fd<0||write(fd,"peer",4)!=4||close(fd)||unlink(peer)){perror("permission peer file");_exit(4);}
  _exit(0);
 }
 int status;while(waitpid(pid,&status,0)<0)if(errno!=EINTR)return 1;
 if(!WIFEXITED(status)||WEXITSTATUS(status)){fprintf(stderr,"MOUNT_PERMISSION_PEER_STATUS=%d\n",status);return 1;}
 puts("NATIVE_TMPFS_PERMISSION_PASS");fflush(stdout);return 0;
}
static int copy(const char *from,const char *to){int in=open(from,O_RDONLY),out=open(to,O_WRONLY|O_CREAT|O_EXCL,0755);if(in<0||out<0)return -1;char buf[16384];ssize_t n;while((n=read(in,buf,sizeof(buf)))>0){ssize_t off=0;while(off<n){ssize_t w=write(out,buf+off,n-off);if(w<=0)return -1;off+=w;}}close(in);close(out);return n<0?-1:0;}
int main(int argc,char **argv){
 if(argc!=2||geteuid()!=0)return 2;
 setvbuf(stdout,NULL,_IONBF,0);puts("MOUNT_NATIVE_SETUP_BEGIN");
 atexit(cleanup);signal(SIGALRM,timeout);alarm(30);
 char template[]="/var/tmp/rdxnu-mounts-XXXXXX";char *tmp=mkdtemp(template);if(!tmp||chmod(tmp,0755))return 2;strlcpy(directory,tmp,sizeof(directory));
 char path[PATH_MAX];snprintf(path,sizeof(path),"%s/probe",directory);if(copy(argv[1],path))return 2;
 const char *dirs[]={"tmp","run","proc","sys","dev"};for(unsigned i=0;i<5;i++){snprintf(path,sizeof(path),"%s/%s",directory,dirs[i]);if(mkdir(path,0755))return 2;}
 snprintf(path,sizeof(path),"%s/tmp/underlying",directory);int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0644);if(fd<0||write(fd,"native",6)!=6)return 2;close(fd);
 puts("MOUNT_NATIVE_FILES_READY");if(native_control())return 2;
 struct statfs before,after;if(statfs(directory,&before))return 2;
 puts("MOUNT_NATIVE_STATFS_READY");
 uint64_t physical=0;
#ifdef __linux__
 struct sysinfo host;if(sysinfo(&host))return 2;physical=(uint64_t)host.totalram*host.mem_unit;
#else
 size_t physical_size=sizeof(physical);
 if(sysctlbyname("hw.memsize_usable",&physical,&physical_size,NULL,0)){
  physical_size=sizeof(physical);if(sysctlbyname("hw.memsize",&physical,&physical_size,NULL,0))return 2;}
#endif
 pid_t parent=getpid();int output[2],release[2];if(pipe(output)||pipe(release))return 2;fflush(NULL);child=fork();if(child<0)return 2;
 if(!child){
  puts("MOUNT_NATIVE_CHILD_BEGIN");
  struct rlimit limit={0,0};if(setrlimit(RLIMIT_CORE,&limit)||setsid()<0||chroot(directory)||chdir("/"))_exit(120);
#ifndef __linux__
  uint32_t command=1;uint64_t key;size_t bytes=sizeof(key);if(sysctlbyname("kern.rdxnu_linux_domain",&key,&bytes,&command,sizeof(command)))_exit(121);
#endif
#ifndef __linux__
  char oversized[4095];memset(oversized,'x',sizeof(oversized));char empty=0;
  errno=0;if(sysctlbyname("kern.rdxnu_linux_cmdline",NULL,NULL,"bad\n",4)!=-1||errno!=EINVAL){perror("CMDLINE_INVALID_CONTROL");_exit(124);}
  errno=0;if(sysctlbyname("kern.rdxnu_linux_cmdline",NULL,NULL,oversized,sizeof(oversized))!=-1||errno!=E2BIG){perror("CMDLINE_INVALID_LENGTH");_exit(124);}
  if(sysctlbyname("kern.rdxnu_linux_cmdline",NULL,NULL,"rdxnu.probe=1",13)){perror("CMDLINE_SET");_exit(124);}
  if(sysctlbyname("kern.rdxnu_linux_cmdline",NULL,NULL,&empty,1)){perror("CMDLINE_CLEAR");_exit(124);}
#endif
  puts("MOUNT_NATIVE_DOMAIN_READY");
  close(output[0]);close(release[1]);if(dup2(output[1],1)<0||dup2(output[1],2)<0||dup2(release[0],3)<0)_exit(122);if(output[1]>3)close(output[1]);if(release[0]>3)close(release[0]);
  char *args[]={"/probe",NULL},*env[]={NULL};execve(args[0],args,env);_exit(123);
 }
 close(output[1]);close(release[0]);int released=0;char bytes[4096]={0};size_t used=0;while(used<sizeof(bytes)-1){
#ifndef __linux__
 struct pollfd pollfd={.fd=output[0],.events=POLLIN};
 if(poll(&pollfd,1,1000)==0){uint64_t trace=0;size_t trace_size=sizeof(trace);if(!sysctlbyname("kern.rdxnu_mount_trace",&trace,&trace_size,NULL,0))printf("MOUNT_KERNEL_TRACE step=%u errno=%u\n",(unsigned)(trace>>32),(unsigned)trace);continue;}
#endif
 ssize_t n=read(output[0],bytes+used,sizeof(bytes)-1-used);if(n<0&&errno==EINTR)continue;if(n<=0)break;if(write(1,bytes+used,n)!=n)return 2;used+=n;if(!released&&strstr(bytes,"MOUNT_PERMISSION_READY\n")){if(permissions()||write(release[1],"P",1)!=1)return 1;released=1;}}close(output[0]);close(release[1]);
 int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 2;child=0;alarm(0);
 printf("LINUX_MOUNTS_RESULT status=%d\n",status);fflush(stdout);
 snprintf(path,sizeof(path),"%s/tmp",directory);if(statfs(path,&after))return 2;
#ifndef __linux__
 if(strcmp(after.f_fstypename,before.f_fstypename)||memcmp(&before.f_fsid,&after.f_fsid,sizeof(before.f_fsid)))return 1;
#else
 if(after.f_type!=before.f_type||memcmp(&before.f_fsid,&after.f_fsid,sizeof(before.f_fsid)))return 1;
#endif
 if(!WIFEXITED(status)||WEXITSTATUS(status)||!strstr(bytes,"LINUX_TMPFS_MOUNT_PASS\n")||getpid()!=parent||!released)return 1;
#ifndef __linux__
 if(!strstr(bytes,"PROC_CMDLINE_LENGTH=1\n")){fprintf(stderr,"PROC_CMDLINE_DEFAULT_MISMATCH\n");return 1;}
#endif
 const char *reported=strstr(bytes,"SYSINFO_TOTAL_BYTES=");
 if(!reported||strtoull(reported+strlen("SYSINFO_TOTAL_BYTES="),NULL,10)!=physical){fprintf(stderr,"SYSINFO_NATIVE_TOTAL_MISMATCH expected=%llu\n",(unsigned long long)physical);return 1;}
 snprintf(path,sizeof(path),"%s/tmp/underlying",directory);unlink(path);
 for(unsigned i=0;i<5;i++){snprintf(path,sizeof(path),"%s/%s",directory,dirs[i]);rmdir(path);}
 snprintf(path,sizeof(path),"%s/probe",directory);unlink(path);rmdir(directory);*directory=0;
 puts("NATIVE_MOUNTS_CONTROL_PASS: original native filesystem and supervisor restored");return 0;
}
