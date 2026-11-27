/* Disposable VM control: does Apple's real tmpfs dispatch native char devices? */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
int main(void){
 int vm=0;size_t length=sizeof(vm);struct utsname version;
 if(geteuid()!=0||sysctlbyname("kern.hv_vmm_present",&vm,&length,NULL,0)||vm!=1||uname(&version)||!strstr(version.version,"ARM64_VMAPPLE"))return 2;
 char directory[]="/var/tmp/rdxnu-device-control-XXXXXX";if(!mkdtemp(directory))return 2;
 struct {uint64_t pages,nodes,options;} args={1048576/(uint64_t)getpagesize(),64,0};
 if(mount("tmpfs",directory,0,&args)){perror("native mount");return 1;}
 int result=1;const char *names[]={"null","zero","random","urandom","tty","console"};
 for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++){
  char source[128],target[256];snprintf(source,sizeof(source),"/dev/%s",names[i]);snprintf(target,sizeof(target),"%s/%s",directory,names[i]);
  struct stat st;if(stat(source,&st)||mknod(target,S_IFCHR|0666,st.st_rdev)){perror("native character node");goto done;}
  printf("NATIVE_DEVICE_NODE name=%s rdev=%u\n",names[i],(unsigned)st.st_rdev);
  if(i<4){int fd=open(target,O_RDWR);if(fd<0){perror("native char open");goto done;}unsigned char data[16];memset(data,0x55,sizeof(data));ssize_t got=read(fd,data,sizeof(data));
   if((i==0&&got!=0)||(i>0&&got!=sizeof(data))){perror("native char read");close(fd);goto done;}
   if(i==1)for(unsigned j=0;j<sizeof(data);j++)if(data[j]){close(fd);goto done;}
   if(i==0&&write(fd,data,sizeof(data))!=sizeof(data)){close(fd);goto done;}close(fd);
  }
 }
 result=0;puts("NATIVE_TMPFS_DEVICE_DISPATCH_PASS");
done:
 if(unmount(directory,MNT_FORCE)){perror("native unmount");result=1;}rmdir(directory);return result;
}
