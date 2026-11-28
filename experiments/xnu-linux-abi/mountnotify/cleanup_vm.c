/* Administrative recovery for the disposable, UUID-pinned VM root only.
 * Unmount actual overmount layers; never infer teardown from process exit. */
#include <sys/types.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <uuid/uuid.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
int main(void)
{
    const char *root="/Library/RDXNU/arch-root";
    int hv=0;size_t bytes=sizeof(hv);struct utsname name;
    if(geteuid()||sysctlbyname("kern.hv_vmm_present",&hv,&bytes,NULL,0)||hv!=1||
       uname(&name)||!strstr(name.version,"ARM64_VMAPPLE"))return 2;
    struct attrlist request={.bitmapcount=ATTR_BIT_MAP_COUNT,.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID};
    struct {uint32_t length;uuid_t uuid;} volume={0};uuid_t expected;struct statfs base;
    if(uuid_parse("4EC5F282-BDFD-4D58-8F2C-D28C724C6BBD",expected)||
       getattrlist(root,&request,&volume,sizeof(volume),0)||volume.length!=sizeof(volume)||
       uuid_compare(volume.uuid,expected)||statfs(root,&base)||strcmp(base.f_fstypename,"apfs"))return 2;
    static const struct {const char *path,*type;} targets[]={
        {"/sys/fs/cgroup","rdcgroup"},{"/dev/pts","rddevpts"},{"/dev/shm","tmpfs"},
        {"/run","tmpfs"},{"/tmp","tmpfs"},{"/sys","rdsysfs"},{"/proc","rdprocfs"},{"/dev","rddevfs"}};
    for(unsigned i=0;i<sizeof(targets)/sizeof(targets[0]);i++){
        char path[1024],parent[1024];snprintf(path,sizeof(path),"%s%s",root,targets[i].path);
        strlcpy(parent,path,sizeof(parent));char *slash=strrchr(parent,'/');if(!slash)return 2;*slash=0;
        for(unsigned layer=0;;layer++){
            struct statfs fs,above;
            if(statfs(path,&fs)){if(errno==ENOENT)break;return 3;}
            if(statfs(parent,&above))return 3;
            if(!memcmp(&fs.f_fsid,&above.f_fsid,sizeof(fs.f_fsid)))break;
            if(layer==32||strcmp(fs.f_fstypename,targets[i].type))return 3;
            printf("VM_UNMOUNT path=%s type=%s fsid=%d:%d\n",path,fs.f_fstypename,fs.f_fsid.val[0],fs.f_fsid.val[1]);
            if(unmount(path,MNT_FORCE)){perror("VM_UNMOUNT");return 3;}
        }
    }
    puts("VM_RUNTIME_MOUNTS_CLEANED");return 0;
}
