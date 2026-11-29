#define _GNU_SOURCE
#include <sys/mount.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <linux/mount.h>
#include <sched.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(e) do{if(!(e)){fprintf(stderr,"MOUNTAPI_CHECK line=%d errno=%d: %s\n",__LINE__,errno,#e);return 201;}}while(0)
static int config(int fd,int cmd,const char *key,const char *value)
{return syscall(SYS_fsconfig,fd,cmd,key,value,0);}
static int context(void)
{return syscall(SYS_fsopen,"tmpfs",FSOPEN_CLOEXEC);}
static int detached(int fs)
{return syscall(SYS_fsmount,fs,FSMOUNT_CLOEXEC,MOUNT_ATTR_NOSUID|MOUNT_ATTR_NODEV|MOUNT_ATTR_NOEXEC);}
static int mountinfo_device(const char *path, dev_t device)
{
    FILE *info = fopen("/proc/self/mountinfo", "re");
    CHECK(info);
    char line[4096], target[1024];
    unsigned int maj, min;
    int found = 0;
    while (fgets(line, sizeof(line), info)) {
        if (sscanf(line, "%*u %*u %u:%u %*s %1023s", &maj, &min, target) == 3 &&
                !strcmp(path, target) && makedev(maj, min) == device)
            found = 1;
    }
    CHECK(fclose(info) == 0 && found);
    return 0;
}

static int root_device_identity(void)
{
    const char *alias = "/tmp/root-device-bind";
    struct stat root, descriptor, source, bound;
    struct statx extended;
    struct statfs fs;
    int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(fd >= 0 && fstat(fd, &descriptor) == 0 && close(fd) == 0);
    CHECK(stat("/", &root) == 0 && root.st_dev == descriptor.st_dev);
    CHECK(statx(AT_FDCWD, "/", 0, STATX_BASIC_STATS, &extended) == 0);
    CHECK(makedev(extended.stx_dev_major, extended.stx_dev_minor) == root.st_dev);
    CHECK(statfs("/", &fs) == 0);
    if (fs.f_type == 0x4253584e) /* APFS */
        CHECK(major(root.st_dev) == 0);
    CHECK(mountinfo_device("/", root.st_dev) == 0);
    CHECK(stat("/etc", &source) == 0 && source.st_dev == root.st_dev);
    CHECK(mkdir(alias, 0700) == 0 && mount("/etc", alias, NULL, MS_BIND, NULL) == 0);
    CHECK(stat(alias, &bound) == 0 && bound.st_dev == root.st_dev && bound.st_ino == source.st_ino);
    CHECK(mountinfo_device(alias, root.st_dev) == 0);
    CHECK(umount2(alias, MNT_DETACH) == 0 && rmdir(alias) == 0);
    dprintf(STDOUT_FILENO, "LINUX_ROOT_DEVICE_IDENTITY_PASS\n");
    return 0;
}

static int bind_mountinfo(const char *target,int readonly)
{
    FILE *info=fopen("/proc/self/mountinfo","re");
    CHECK(info);
    char expect[128],line[1024];
    CHECK(snprintf(expect,sizeof(expect)," /source/sub\\040dir %s ",target)>0);
    int count=0;
    while(fgets(line,sizeof(line),info)){
        char *entry=strstr(line,expect);
        if(!entry)continue;
        const char *flags=entry+strlen(expect),*separator=strstr(flags," - tmpfs ");
        CHECK(separator&&strncmp(flags,readonly?"ro":"rw",2)==0);
        const char *super_flags=strchr(separator+sizeof(" - tmpfs ")-1,' ');
        CHECK(super_flags&&strncmp(super_flags+1,"rw",2)==0);
        count++;
    }
    CHECK(fclose(info)==0&&count==1);
    return 0;
}
static int bind_subtree(void)
{
    const char *source="/tmp/source/sub dir",*alias="/tmp/subtree",*tree="/tmp/subtree-tree";
    CHECK(mkdir("/tmp/source",0700)==0&&mkdir(source,0700)==0);
    CHECK(mkdir(alias,0700)==0&&mkdir(tree,0700)==0);
    int file=open("/tmp/subtree/original",O_CREAT|O_WRONLY,0600);
    CHECK(file>=0&&close(file)==0);
    file=open("/tmp/source/sub dir/shared",O_CREAT|O_WRONLY,0600);
    CHECK(file>=0&&write(file,"inode",5)==5&&close(file)==0);
    const char *nested="/tmp/source/sub dir/nested";
    CHECK(mkdir(nested,0700)==0);
    file=open("/tmp/source/sub dir/nested/backing",O_CREAT|O_WRONLY,0600);
    CHECK(file>=0&&close(file)==0);
    CHECK(mount("tmpfs",nested,"tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    CHECK(mount(source,alias,NULL,MS_BIND,NULL)==0);
    errno=0;CHECK(access("/tmp/source/sub dir/nested/backing",F_OK)==-1&&errno==ENOENT);
    CHECK(access("/tmp/subtree/nested/backing",F_OK)==0);
    struct stat lower,upper,backing_parent,mount_parent;
    CHECK(stat(source,&lower)==0&&stat(alias,&upper)==0);
    CHECK(lower.st_dev==upper.st_dev&&lower.st_ino==upper.st_ino);
    CHECK(stat("/tmp",&backing_parent)==0&&stat("/tmp/subtree/..",&mount_parent)==0);
    CHECK(mount_parent.st_dev==backing_parent.st_dev&&mount_parent.st_ino==backing_parent.st_ino);
    CHECK(bind_mountinfo(alias,0)==0);
    errno=0;CHECK(access("/tmp/subtree/original",F_OK)==-1&&errno==ENOENT);
    int separate=syscall(SYS_open_tree,AT_FDCWD,source,OPEN_TREE_CLONE|OPEN_TREE_CLOEXEC);
    CHECK(separate>=0);
    CHECK(syscall(SYS_move_mount,separate,"",AT_FDCWD,tree,MOVE_MOUNT_F_EMPTY_PATH)==0);
    CHECK(close(separate)==0&&bind_mountinfo(tree,0)==0);
    CHECK(mount(NULL,alias,NULL,MS_REMOUNT|MS_BIND|MS_RDONLY|MS_NOSUID|MS_NODEV,NULL)==0);
    struct statfs restricted,unrestricted;
    CHECK(statfs(alias,&restricted)==0&&statfs(tree,&unrestricted)==0);
    CHECK((restricted.f_flags&ST_RDONLY)&&!(unrestricted.f_flags&ST_RDONLY));
    CHECK(bind_mountinfo(alias,1)==0&&bind_mountinfo(tree,0)==0);
    errno=0;CHECK(open("/tmp/subtree/shared",O_WRONLY)==-1&&errno==EROFS);
    file=open("/tmp/subtree-tree/shared",O_WRONLY|O_APPEND);
    CHECK(file>=0&&write(file,"-same",5)==5&&close(file)==0);
    file=open("/tmp/subtree/shared",O_RDONLY);
    char data[11]={};
    CHECK(file>=0&&read(file,data,10)==10&&strcmp(data,"inode-same")==0&&close(file)==0);
    CHECK(mount(NULL,alias,NULL,MS_REMOUNT|MS_BIND|MS_NOSUID|MS_NODEV,NULL)==0);
    file=open("/tmp/subtree/shared",O_WRONLY);
    CHECK(file>=0&&close(file)==0);
    CHECK(umount(tree)==0&&umount(alias)==0&&umount(nested)==0&&access("/tmp/subtree/original",F_OK)==0);
    puts("LINUX_BIND_SUBTREE_PASS");
    return 0;
}
static int mountinfo_has(const char *target)
{
    FILE *info=fopen("/proc/self/mountinfo","re");
    if(!info)return -1;
    char needle[128],line[1024];
    snprintf(needle,sizeof(needle)," %s ",target);
    int found=0;
    while(fgets(line,sizeof(line),info))if(strstr(line,needle))found++;
    fclose(info);
    return found;
}
static int file_binds(void)
{
    const char *target="/tmp/view-private/device";
    int placeholder=open(target,O_CREAT|O_WRONLY,0600);
    CHECK(placeholder>=0&&write(placeholder,"file",4)==4&&close(placeholder)==0);
    errno=0;CHECK(mount("/dev/null","/tmp/view-alias",NULL,MS_BIND,NULL)==-1&&errno==ENOTDIR);
    CHECK(mount("/dev/full",target,NULL,MS_BIND,NULL)==0);
    int full=open(target,O_WRONLY);
    CHECK(full>=0);
    errno=0;CHECK(write(full,"x",1)==-1&&errno==ENOSPC&&close(full)==0);
    struct stat source,alias;
    CHECK(stat("/dev/null",&source)==0);
    CHECK(mount("/dev/null",target,NULL,MS_BIND,NULL)==0);
    CHECK(stat(target,&alias)==0&&S_ISCHR(alias.st_mode));
    CHECK(source.st_rdev==alias.st_rdev&&source.st_ino==alias.st_ino&&source.st_dev==alias.st_dev);
    CHECK(mountinfo_has(target)==2);
    int null=open(target,O_RDWR);
    char data[5]={};
    CHECK(null>=0&&read(null,data,1)==0&&write(null,"x",1)==1);
    CHECK(umount2(target,MNT_DETACH)==0&&umount2(target,MNT_DETACH)==0);
    CHECK(write(null,"x",1)==1&&close(null)==0);
    placeholder=open(target,O_RDONLY);
    CHECK(placeholder>=0&&read(placeholder,data,4)==4&&!strcmp(data,"file")&&close(placeholder)==0);
    CHECK(mount(target,"/tmp/view-plain",NULL,MS_BIND,NULL)==0);
    CHECK(stat("/tmp/view-plain",&alias)==0&&S_ISREG(alias.st_mode));
    CHECK(stat(target,&source)==0&&alias.st_ino==source.st_ino);
    CHECK(umount2("/tmp/view-plain",MNT_DETACH)==0);
    return 0;
}
static int moved_mount_tree(void)
{
    const char *from="/tmp/view-from",*to="/tmp/view-destination/slot";
    CHECK(mkdir(from,0700)==0&&mkdir("/tmp/view-destination",0700)==0&&mkdir(to,0700)==0);
    CHECK(mount("tmpfs",from,"tmpfs",MS_NOSUID,"size=1m")==0);
    CHECK(mkdir("/tmp/view-from/kid",0700)==0);
    CHECK(mount("tmpfs","/tmp/view-from/kid","tmpfs",MS_NOSUID,"size=1m")==0);
    int device=open("/tmp/view-from/kid/null",O_CREAT|O_WRONLY,0600);
    CHECK(device>=0&&close(device)==0);
    CHECK(mount("/dev/null","/tmp/view-from/kid/null",NULL,MS_BIND,NULL)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        CHECK(unshare(CLONE_NEWNS)==0);
        int dir=open("/tmp/view-from/kid",O_RDONLY|O_DIRECTORY);
        CHECK(dir>=0&&fchdir(dir)==0);
        struct statx before,after;
        CHECK(statx(AT_FDCWD,from,0,STATX_MNT_ID,&before)==0&&(before.stx_mask&STATX_MNT_ID));
        errno=0;CHECK(mount(from,"/tmp/view-from/kid",NULL,MS_MOVE,NULL)==-1&&errno==ELOOP);
        CHECK(mountinfo_has(from)==1);
        CHECK(mount(from,to,NULL,MS_MOVE,NULL)==0);
        CHECK(statx(AT_FDCWD,to,0,STATX_MNT_ID,&after)==0&&before.stx_mnt_id==after.stx_mnt_id);
        CHECK(mountinfo_has(from)==0&&mountinfo_has(to)==1);
        CHECK(mountinfo_has("/tmp/view-destination/slot/kid/null")==1);
        CHECK(access("/tmp/view-from/kid",F_OK)==-1&&errno==ENOENT);
        char path[128],link[32];
        CHECK(getcwd(path,sizeof(path))&&!strcmp(path,"/tmp/view-destination/slot/kid"));
        snprintf(link,sizeof(link),"/proc/self/fd/%d",dir);
        ssize_t length=readlink(link,path,sizeof(path)-1);
        CHECK(length>0);
        path[length]=0;
        CHECK(!strcmp(path,"/tmp/view-destination/slot/kid"));
        CHECK(chdir("../..")==0&&getcwd(path,sizeof(path))&&!strcmp(path,"/tmp/view-destination"));
        device=openat(dir,"null",O_WRONLY);
        CHECK(device>=0&&write(device,"x",1)==1&&close(device)==0&&close(dir)==0);
        CHECK(unshare(CLONE_NEWNS)==0&&mountinfo_has(to)==1);
        CHECK(umount2(to,MNT_DETACH)==0&&mountinfo_has(to)==0);
        _exit(0);
    }
    int status;
    CHECK(waitpid(child,&status,0)==child&&status==0);
    CHECK(access("/tmp/view-from/kid/null",F_OK)==0&&mountinfo_has(from)==1&&mountinfo_has(to)==0);
    CHECK(umount2(from,MNT_DETACH)==0);
    return 0;
}
static int readonly_mount_tree(void)
{
    const char *source="/tmp/attr-source",*alias="/tmp/attr-alias";
    CHECK(mkdir(source,0700)==0&&mkdir(alias,0700)==0);
    CHECK(mkdir("/tmp/attr-source/kid",0700)==0);
    CHECK(mount("tmpfs","/tmp/attr-source/kid","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    int file=open("/tmp/attr-source/kid/data",O_CREAT|O_WRONLY,0700);
    CHECK(file>=0&&write(file,"data",4)==4&&close(file)==0);
    CHECK(mount(source,alias,NULL,MS_BIND|MS_REC,NULL)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        CHECK(unshare(CLONE_NEWNS)==0);
        const char *path="/tmp/attr-alias/kid/data";
        struct mount_attr ro={.attr_set=MOUNT_ATTR_RDONLY};
        file=open(path,O_WRONLY);
        CHECK(file>=0);
        errno=0;CHECK(syscall(SYS_mount_setattr,AT_FDCWD,alias,AT_RECURSIVE,&ro,sizeof(ro))==-1&&errno==EBUSY);
        CHECK(close(file)==0);
        CHECK(syscall(SYS_mount_setattr,AT_FDCWD,alias,AT_SYMLINK_NOFOLLOW|AT_RECURSIVE,&ro,sizeof(ro))==0);
        struct statfs state;
        CHECK(statfs(alias,&state)==0&&(state.f_flags&ST_RDONLY));
        CHECK(statfs(path,&state)==0&&(state.f_flags&ST_RDONLY));
        errno=0;CHECK(open(path,O_WRONLY)==-1&&errno==EROFS);
        errno=0;CHECK(unlink(path)==-1&&errno==EROFS);
        errno=0;CHECK(mkdir("/tmp/attr-alias/kid/forbidden",0700)==-1&&errno==EROFS);
        file=open("/tmp/attr-source/kid/data",O_WRONLY);
        CHECK(file>=0&&close(file)==0);
        CHECK(mount(NULL,"/tmp/attr-alias/kid",NULL,MS_REMOUNT|MS_BIND|MS_NOSUID|MS_NODEV|MS_RDONLY|MS_NOEXEC,NULL)==0);
        CHECK(statfs(path,&state)==0&&(state.f_flags&(ST_RDONLY|ST_NOEXEC))==(ST_RDONLY|ST_NOEXEC));
        errno=0;CHECK(access(path,X_OK)==-1&&errno==EACCES);
        char *args[]={(char *)path,NULL},*env[]={NULL};
        errno=0;CHECK(execve(path,args,env)==-1&&errno==EACCES);
        int mapped=open(path,O_RDONLY);
        CHECK(mapped>=0);
        size_t pagesize=(size_t)sysconf(_SC_PAGESIZE);
        errno=0;CHECK(mmap(NULL,pagesize,PROT_READ|PROT_EXEC,MAP_PRIVATE,mapped,0)==MAP_FAILED&&errno==EPERM);
        char *shared=mmap(NULL,pagesize,PROT_READ,MAP_SHARED,mapped,0);
        char *copy=mmap(NULL,pagesize,PROT_READ|PROT_WRITE,MAP_PRIVATE,mapped,0);
        CHECK(shared!=MAP_FAILED&&copy!=MAP_FAILED&&close(mapped)==0);
        CHECK(!memcmp(shared,"data",4)&&!memcmp(copy,"data",4));
        copy[0]='c';
        CHECK(shared[0]=='d'&&copy[0]=='c');
        errno=0;CHECK(mprotect(copy,pagesize,PROT_READ|PROT_EXEC)==-1&&errno==EACCES);
        errno=0;CHECK(mprotect(shared,pagesize,PROT_READ|PROT_WRITE)==-1&&errno==EACCES);
        int original=open("/tmp/attr-source/kid/data",O_RDWR);
        CHECK(original>=0&&pwrite(original,"M",1,0)==1&&close(original)==0);
        CHECK(shared[0]=='M'&&copy[0]=='c');
        CHECK(munmap(shared,pagesize)==0&&munmap(copy,pagesize)==0);
        CHECK(access("/tmp/attr-source/kid/data",X_OK)==0);
        CHECK(mount(NULL,"/tmp/attr-alias/kid",NULL,MS_REMOUNT|MS_BIND|MS_NOSUID|MS_NODEV,NULL)==0);
        CHECK(statfs(path,&state)==0&&!(state.f_flags&ST_NOEXEC)&&access(path,X_OK)==0);
        file=open(path,O_WRONLY);
        CHECK(file>=0&&close(file)==0);
        CHECK(statfs(alias,&state)==0&&(state.f_flags&ST_RDONLY));
        CHECK(mkdir("/tmp/attr-local",0700)==0);
        CHECK(mount("tmpfs","/tmp/attr-local","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
        CHECK(mount(NULL,"/tmp/attr-local",NULL,MS_REMOUNT|MS_BIND|MS_NOSUID|MS_NODEV|MS_RDONLY,NULL)==0);
        errno=0;CHECK(mkdir("/tmp/attr-local/forbidden",0700)==-1&&errno==EROFS);
        _exit(0);
    }
    int status;
    CHECK(waitpid(child,&status,0)==child&&status==0);
    CHECK(mkdir("/tmp/attr-alias/writable",0700)==0);
    CHECK(access("/tmp/attr-alias/kid/data",X_OK)==0);
    file=open("/tmp/attr-alias/kid/data",O_WRONLY);
    CHECK(file>=0&&close(file)==0);
    CHECK(umount2(alias,MNT_DETACH)==0&&umount2("/tmp/attr-source/kid",MNT_DETACH)==0);
    dprintf(STDOUT_FILENO,"LINUX_BIND_FILE_MMAP_PASS\n");
    return 0;
}
static int move_to_root(void)
{
    const char *source="/tmp/root-move";
    CHECK(mkdir(source,0700)==0);
    CHECK(mount("tmpfs",source,"tmpfs",MS_NOSUID,"size=1m")==0);
    CHECK(mkdir("/tmp/root-move/runtime",0700)==0);
    CHECK(mount("tmpfs","/tmp/root-move/runtime","tmpfs",MS_NOSUID,"size=1m")==0);
    int fd=open("/tmp/root-move/runtime/marker",O_CREAT|O_RDWR,0600);
    CHECK(fd>=0&&write(fd,"moved",5)==5&&close(fd)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        CHECK(unshare(CLONE_NEWNS)==0);
        CHECK(mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)==0);
        struct statx before,after;
        CHECK(statx(AT_FDCWD,source,0,STATX_MNT_ID,&before)==0&&(before.stx_mask&STATX_MNT_ID));
        int rootfd=open(source,O_PATH|O_DIRECTORY);
        CHECK(rootfd>=0&&fchdir(rootfd)==0);
        CHECK(mount(".","/",NULL,MS_MOVE,NULL)==0);
        CHECK(chroot(".")==0&&chdir(".")==0&&close(rootfd)==0);
        CHECK(statx(AT_FDCWD,"/",0,STATX_MNT_ID,&after)==0&&before.stx_mnt_id==after.stx_mnt_id);
        errno=0;CHECK(access("/tmp/root-move",F_OK)==-1&&errno==ENOENT);
        char path[16],data[6]={};
        CHECK(chdir("/runtime/../..")==0&&getcwd(path,sizeof(path))&&!strcmp(path,"/"));
        fd=open("runtime/marker",O_RDONLY);
        CHECK(fd>=0&&read(fd,data,5)==5&&!strcmp(data,"moved")&&close(fd)==0);
        _exit(0);
    }
    int status;
    CHECK(waitpid(child,&status,0)==child&&status==0);
    CHECK(access("/tmp/root-move/runtime/marker",F_OK)==0&&mountinfo_has(source)==1);
    CHECK(umount2(source,MNT_DETACH)==0);
    dprintf(STDOUT_FILENO,"LINUX_MOUNT_MOVE_ROOT_PASS\n");
    return 0;
}
static int shared_group(const char *target)
{
    FILE *info=fopen("/proc/self/mountinfo","re");
    if(!info)return -1;
    char line[1024],needle[128];
    snprintf(needle,sizeof(needle)," %s ",target);
    int group=0;
    while(fgets(line,sizeof(line),info)){
        char *match=strstr(line,needle);
        if(!match)continue;
        char *peer=strstr(match+strlen(needle)," shared:");
        if(peer)group=atoi(peer+8);
    }
    fclose(info);
    return group;
}
static int shared_mount_tree(void)
{
    const char *root="/tmp/shared-tree",*one="/tmp/shared-tree/one",*two="/tmp/shared-tree/two";
    CHECK(mkdir(root,0700)==0&&mount("tmpfs",root,"tmpfs",0,"size=1m")==0);
    CHECK(mkdir(one,0700)==0&&mount("tmpfs",one,"tmpfs",0,"size=1m")==0);
    CHECK(mkdir(two,0700)==0&&mkdir("/tmp/shared-tree/one/nested",0700)==0);
    CHECK(mount(NULL,root,NULL,MS_SHARED|MS_REC,NULL)==0);
    int root_group=shared_group(root),one_group=shared_group(one);
    CHECK(root_group>0&&one_group>0&&root_group!=one_group);
    int tx[2],rx[2];CHECK(pipe(tx)==0&&pipe(rx)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        close(tx[1]);close(rx[0]);
        CHECK(unshare(CLONE_NEWNS)==0);
        CHECK(shared_group(root)==root_group&&shared_group(one)==one_group);
        CHECK(write(rx[1],"s",1)==1);
        char token;
        CHECK(read(tx[0],&token,1)==1&&token=='a');
        CHECK(mountinfo_has(two)==1&&shared_group(two)>0);
        CHECK(mount("tmpfs","/tmp/shared-tree/one/nested","tmpfs",0,"size=1m")==0);
        CHECK(write(rx[1],"b",1)==1&&read(tx[0],&token,1)==1&&token=='c');
        CHECK(mountinfo_has(two)==0);
        CHECK(mount(NULL,root,NULL,MS_PRIVATE|MS_REC,NULL)==0&&shared_group(root)==0&&shared_group(one)==0);
        CHECK(write(rx[1],"p",1)==1&&read(tx[0],&token,1)==1&&token=='d');
        CHECK(mountinfo_has(two)==0);
        _exit(0);
    }
    close(tx[0]);close(rx[1]);char token;
    CHECK(read(rx[0],&token,1)==1&&token=='s');
    CHECK(mount("tmpfs",two,"tmpfs",0,"size=1m")==0&&write(tx[1],"a",1)==1);
    CHECK(read(rx[0],&token,1)==1&&token=='b');
    CHECK(mountinfo_has("/tmp/shared-tree/one/nested")==1);
    CHECK(umount2(two,MNT_DETACH)==0&&write(tx[1],"c",1)==1);
    CHECK(read(rx[0],&token,1)==1&&token=='p');
    CHECK(mount("tmpfs",two,"tmpfs",0,"size=1m")==0&&write(tx[1],"d",1)==1);
    int status;CHECK(waitpid(child,&status,0)==child&&status==0);
    CHECK(close(tx[1])==0&&close(rx[0])==0&&umount2(root,MNT_DETACH)==0);
    dprintf(STDOUT_FILENO,"LINUX_MOUNT_SHARED_PEERS_PASS\n");
    return 0;
}
static int mount_view_child(int ready,int resume,int observe)
{
    CHECK(unshare(CLONE_NEWNS)==0);
    CHECK(root_device_identity()==0);
    CHECK(mount(NULL,"/tmp",NULL,MS_REC|MS_PRIVATE,NULL)==0);
    CHECK(mount(NULL,"/tmp",NULL,MS_REC|MS_SLAVE,NULL)==0);
    CHECK(mount(NULL,"/",NULL,MS_REC|MS_SLAVE,NULL)==0);
    errno=0;CHECK(mount(NULL,"/tmp/view-private",NULL,MS_SLAVE,NULL)==-1&&errno==EINVAL);
    errno=0;CHECK(mount(NULL,"/tmp/no-such-propagation-target",NULL,MS_SLAVE,NULL)==-1&&errno==ENOENT);
    errno=0;CHECK(mount(NULL,"/tmp",NULL,MS_SLAVE|MS_PRIVATE,NULL)==-1&&errno==EINVAL);
    CHECK(access("/tmp/view-private/under",F_OK)==0);
    CHECK(mount("tmpfs","/tmp/view-private","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    CHECK(mountinfo_has("/tmp/view-private")==1);
    CHECK(file_binds()==0);
    CHECK(moved_mount_tree()==0);
    CHECK(readonly_mount_tree()==0);
    CHECK(move_to_root()==0);
    CHECK(shared_mount_tree()==0);
    int fd=open("/tmp/view-private/secret",O_CREAT|O_RDWR,0600);
    CHECK(fd>=0&&write(fd,"private",7)==7);
    CHECK(mkdir("/tmp/view-private/kid",0700)==0);
    CHECK(mount("tmpfs","/tmp/view-private/kid","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    int covered=open("/tmp/view-private/kid/covered",O_CREAT|O_WRONLY,0600);
    CHECK(covered>=0&&close(covered)==0);
    CHECK(mount("tmpfs","/tmp/view-private/kid","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    int nested=open("/tmp/view-private/kid/nested",O_CREAT|O_WRONLY,0600);
    CHECK(nested>=0&&write(nested,"nested",6)==6&&close(nested)==0);
    int device=open("/tmp/view-private/kid/device",O_CREAT|O_WRONLY,0600);
    CHECK(device>=0&&close(device)==0);
    CHECK(mount("/dev/null","/tmp/view-private/kid/device",NULL,MS_BIND,NULL)==0);
    CHECK(mount("/","/tmp/view-tree",NULL,MS_BIND|MS_REC,NULL)==0);
    CHECK(access("/tmp/view-tree/etc/os-release",R_OK)==0);
    CHECK(mountinfo_has("/tmp/view-tree/tmp")==1);
    CHECK(mountinfo_has("/tmp/view-tree/tmp/view-private/kid")==2);
    CHECK(mountinfo_has("/tmp/view-tree/tmp/view-private/kid/device")==1);
    device=open("/tmp/view-tree/tmp/view-private/kid/device",O_RDWR);
    CHECK(device>=0&&write(device,"x",1)==1&&close(device)==0);
    CHECK(mountinfo_has("/tmp/view-tree/tmp/view-tree")==0);
    errno=0;CHECK(access("/tmp/view-tree/tmp/view-private/kid/covered",F_OK)==-1&&errno==ENOENT);
    nested=open("/tmp/view-tree/tmp/view-private/kid/nested",O_RDONLY);
    CHECK(nested>=0);
    CHECK(umount2("/tmp/view-tree",MNT_DETACH)==0);
    CHECK(mountinfo_has("/tmp/view-tree/tmp/view-private/kid")==0);
    char nested_data[7]={};
    CHECK(read(nested,nested_data,6)==6&&strcmp(nested_data,"nested")==0&&close(nested)==0);
    CHECK(access("/tmp/view-private/kid/nested",F_OK)==0);
    CHECK(umount2("/tmp/view-private/kid",MNT_DETACH)==0);
    CHECK(access("/tmp/view-private/kid/covered",F_OK)==0);
    CHECK(umount2("/tmp/view-private/kid",MNT_DETACH)==0);
    CHECK(mount("/tmp/view-private","/tmp/view-alias",NULL,MS_BIND,NULL)==0);
    CHECK(mount(NULL,"/tmp",NULL,MS_REC|MS_SLAVE,NULL)==0);
    CHECK(access("/tmp/view-alias/secret",F_OK)==0);
    if(observe){
        char answer;
        CHECK(write(30,"r",1)==1&&read(31,&answer,1)==1&&answer=='y');
    }
    CHECK(write(ready,"r",1)==1);
    char token;
    CHECK(read(resume,&token,1)==1&&token=='g');
    CHECK(mountinfo_has("/tmp/view-later")==0);
    errno=0;CHECK(access("/tmp/view-later/added",F_OK)==-1&&errno==ENOENT);
    pid_t descendant=fork();CHECK(descendant>=0);
    if(!descendant){
        if(unshare(CLONE_NEWNS)||umount2("/tmp/view-alias",MNT_DETACH)||
            access("/tmp/view-private/secret",F_OK)||!access("/tmp/view-alias/secret",F_OK))_exit(202);
        _exit(0);
    }
    int status;
    CHECK(waitpid(descendant,&status,0)==descendant&&status==0);
    CHECK(access("/tmp/view-alias/secret",F_OK)==0);
    CHECK(umount2("/tmp/view-alias",MNT_DETACH)==0);
    CHECK(umount2("/tmp/view-private",MNT_DETACH)==0);
    CHECK(access("/tmp/view-private/under",F_OK)==0&&mountinfo_has("/tmp/view-private")==0);
    char data[8]={};
    CHECK(lseek(fd,0,SEEK_SET)==0&&read(fd,data,7)==7&&strcmp(data,"private")==0&&close(fd)==0);
    return 0;
}
static int mount_view(int observe)
{
    CHECK(mkdir("/tmp/view-private",0700)==0);
    CHECK(mkdir("/tmp/view-later",0700)==0&&mkdir("/tmp/view-alias",0700)==0);
    CHECK(mkdir("/tmp/view-tree",0700)==0);
    int fd=open("/tmp/view-private/under",O_CREAT|O_WRONLY,0600);CHECK(fd>=0&&close(fd)==0);
    fd=open("/tmp/view-plain",O_CREAT|O_WRONLY,0600);CHECK(fd>=0&&close(fd)==0);
    int ready[2],resume[2];
    CHECK(pipe(ready)==0&&pipe(resume)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        close(ready[0]);close(resume[1]);
        _exit(mount_view_child(ready[1],resume[0],observe));
    }
    close(ready[1]);close(resume[0]);
    char token;
    CHECK(read(ready[0],&token,1)==1&&token=='r'&&close(ready[0])==0);
    CHECK(mountinfo_has("/tmp/view-private")==0);
    errno=0;CHECK(access("/tmp/view-private/secret",F_OK)==-1&&errno==ENOENT);
    CHECK(access("/tmp/view-private/under",F_OK)==0);
    CHECK(mount("tmpfs","/tmp/view-later","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    fd=open("/tmp/view-later/added",O_CREAT|O_WRONLY,0600);CHECK(fd>=0&&close(fd)==0);
    CHECK(mountinfo_has("/tmp/view-later")==1&&write(resume[1],"g",1)==1&&close(resume[1])==0);
    int status;
    CHECK(waitpid(child,&status,0)==child&&status==0);
    CHECK(umount("/tmp/view-later")==0&&access("/tmp/view-private/under",F_OK)==0);
    puts("LINUX_PRIVATE_MOUNT_VIEW_PASS");
    return 0;
}
int main(int argc,char **argv)
{
    CHECK(mount("tmpfs","/tmp","tmpfs",MS_NOSUID|MS_NODEV,"mode=1777,size=8m")==0);
    CHECK(mount("proc","/proc","proc",MS_NOSUID|MS_NODEV,NULL)==0);
    if(argc==2&&!strcmp(argv[1],"native-observer"))
        CHECK(mount("devtmpfs","/dev","devtmpfs",MS_NOSUID,NULL)==0);
    CHECK(bind_subtree()==0);
    CHECK(mount_view(argc==2&&!strcmp(argv[1],"native-observer"))==0);
    CHECK(mkdir("/tmp/attached",0700)==0);
    errno=0;CHECK(syscall(SYS_fsopen,NULL,0)==-1&&errno==EFAULT);
    errno=0;CHECK(syscall(SYS_fsopen,"tmpfs",2)==-1&&errno==EINVAL);
    int fs=context();CHECK(fs>=0&&fcntl(fs,F_GETFD)==FD_CLOEXEC);
    errno=0;CHECK(detached(fs)==-1&&errno==EINVAL);
    errno=0;CHECK(config(fs,FSCONFIG_SET_FLAG,"unknown-option",NULL)==-1&&errno==EINVAL);
    CHECK(config(fs,FSCONFIG_SET_STRING,"size","1m")==0);
    CHECK(config(fs,FSCONFIG_SET_STRING,"nr_inodes","64")==0);
    CHECK(config(fs,FSCONFIG_SET_STRING,"mode","0700")==0);
    int protected=open("/tmp/root-only",O_CREAT|O_EXCL|O_WRONLY,0600);CHECK(protected>=0&&close(protected)==0);
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        if(setgid(65534)||setuid(65534))_exit(202);
        uid_t ruid,euid,suid;gid_t rgid,egid,sgid;
        if(getresuid(&ruid,&euid,&suid)||ruid!=65534||euid!=65534||suid!=65534)_exit(206);
        if(getresgid(&rgid,&egid,&sgid)||rgid!=65534||egid!=65534||sgid!=65534)_exit(207);
        errno=0;if(setuid(0)!=-1||errno!=EPERM)_exit(208);
        errno=0;if(setgid(0)!=-1||errno!=EPERM)_exit(209);
        errno=0;if(open("/tmp/root-only",O_RDONLY)!=-1||errno!=EACCES)_exit(210);
        errno=0;if(context()!=-1||errno!=EPERM)_exit(203);
        if(config(fs,FSCONFIG_SET_STRING,"mode","0700"))_exit(204);
        errno=0;if(config(fs,FSCONFIG_CMD_CREATE,NULL,NULL)!=-1||errno!=EPERM)_exit(205);
        _exit(0);
    }
    int status=0;CHECK(waitpid(child,&status,0)==child);
    if(!WIFEXITED(status)||WEXITSTATUS(status))fprintf(stderr,"MOUNTAPI_PRIVILEGE_CHILD status=%d exit=%d\n",status,WIFEXITED(status)?WEXITSTATUS(status):-1);
    CHECK(WIFEXITED(status)&&WEXITSTATUS(status)==0);
    int copy=dup(fs);CHECK(copy>=0&&close(fs)==0);fs=copy;
    CHECK(config(fs,FSCONFIG_CMD_CREATE,NULL,NULL)==0);
    errno=0;CHECK(config(fs,FSCONFIG_CMD_CREATE,NULL,NULL)==-1&&errno==EBUSY);
    int mfd=detached(fs);CHECK(mfd>=0&&fcntl(mfd,F_GETFD)==FD_CLOEXEC);
    CHECK((fcntl(mfd,F_GETFL)&O_PATH)==O_PATH);
    char path[64];CHECK(snprintf(path,sizeof(path),"/proc/self/fd/%d",mfd)>0);
    int dir=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);CHECK(dir>=0);
    struct stat st;struct statfs before,after;CHECK(fstat(dir,&st)==0&&(st.st_mode&07777)==0700);
    for(int i=0;i<3;i++){
        int parent=openat(dir,"..",O_RDONLY|O_DIRECTORY);struct stat up;
        CHECK(parent>=0&&fstat(parent,&up)==0&&up.st_dev==st.st_dev&&up.st_ino==st.st_ino&&close(parent)==0);
    }
    CHECK(mkdirat(dir,"nested",0700)==0);
    int nested=openat(dir,"nested",O_RDONLY|O_DIRECTORY);CHECK(nested>=0);
    int parent=openat(nested,"..",O_RDONLY|O_DIRECTORY);struct stat up;
    CHECK(parent>=0&&fstat(parent,&up)==0&&up.st_dev==st.st_dev&&up.st_ino==st.st_ino);
    CHECK(close(parent)==0&&close(nested)==0);
    CHECK(fstatfs(dir,&before)==0&&statfs("/tmp/attached",&after)==0&&memcmp(&before.f_fsid,&after.f_fsid,sizeof(before.f_fsid))!=0);
    int file=openat(dir,"secret",O_CREAT|O_EXCL|O_RDWR,0600);CHECK(file>=0&&write(file,"credential",10)==10);
    CHECK(close(file)==0);
    CHECK(config(fs,FSCONFIG_SET_FLAG,"ro",NULL)==0&&config(fs,FSCONFIG_CMD_RECONFIGURE,NULL,NULL)==0);
    errno=0;CHECK(openat(dir,"forbidden",O_CREAT|O_WRONLY,0600)==-1&&errno==EROFS);
    CHECK(syscall(SYS_move_mount,mfd,"",AT_FDCWD,"/tmp/attached",MOVE_MOUNT_F_EMPTY_PATH)==0);
    CHECK(statfs("/tmp/attached",&after)==0&&memcmp(&before.f_fsid,&after.f_fsid,sizeof(before.f_fsid))==0);
    file=open("/tmp/attached/secret",O_RDONLY);char data[16]={};CHECK(file>=0&&read(file,data,sizeof(data))==10&&!strcmp(data,"credential"));
    CHECK(close(file)==0&&close(dir)==0&&close(mfd)==0&&close(fs)==0);
    CHECK(umount("/tmp/attached")==0);
    puts("LINUX_MOUNTAPI_ATTACH_READONLY_PASS");
    /* Lazy credential teardown must preserve old files/cwd and allow a new
     * mount at the same name. The old deferred cleanup must not detach it. */
    CHECK(mount("tmpfs","/tmp/attached","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    dir=open("/tmp/attached",O_RDONLY|O_DIRECTORY);CHECK(dir>=0);
    CHECK(mkdirat(dir,"nested",0700)==0);
    file=openat(dir,"survivor",O_CREAT|O_EXCL|O_RDWR,0600);CHECK(file>=0&&write(file,"old",3)==3);
    CHECK(fchdir(dir)==0&&umount2("/tmp/attached",MNT_DETACH|UMOUNT_NOFOLLOW)==0);
    char cwd[256];errno=0;CHECK(getcwd(cwd,sizeof(cwd))==NULL&&errno==ENOENT);
    CHECK(fstat(dir,&st)==0);
    parent=openat(dir,"..",O_RDONLY|O_DIRECTORY);
    CHECK(parent>=0&&fstat(parent,&up)==0&&up.st_dev==st.st_dev&&up.st_ino==st.st_ino&&close(parent)==0);
    nested=openat(dir,"nested",O_RDONLY|O_DIRECTORY);CHECK(nested>=0);
    parent=openat(nested,"..",O_RDONLY|O_DIRECTORY);
    CHECK(parent>=0&&fstat(parent,&up)==0&&up.st_dev==st.st_dev&&up.st_ino==st.st_ino&&close(parent)==0&&close(nested)==0);
    CHECK(mount("tmpfs","/tmp/attached","tmpfs",MS_NOSUID|MS_NODEV,"size=1m")==0);
    int replacement=open("/tmp/attached/new",O_CREAT|O_EXCL|O_RDWR,0600);
    CHECK(replacement>=0&&write(replacement,"new",3)==3);
    CHECK(lseek(file,0,SEEK_SET)==0&&read(file,data,sizeof(data))==3&&!memcmp(data,"old",3));
    CHECK(chdir("/")==0&&close(dir)==0&&close(file)==0&&sleep(2)==0);
    CHECK(lseek(replacement,0,SEEK_SET)==0&&read(replacement,data,sizeof(data))==3&&!memcmp(data,"new",3));
    CHECK(close(replacement)==0&&umount("/tmp/attached")==0);
    puts("LINUX_MOUNTAPI_LAZY_REPLACEMENT_PASS");
    /* Reopened native directories and cwd retain an orphaned detached mount.
     * Wait across deferred unmount retries, then check the original inode. */
    fs=context();CHECK(fs>=0&&config(fs,FSCONFIG_CMD_CREATE,NULL,NULL)==0);
    mfd=detached(fs);CHECK(mfd>=0);
    dir=openat(mfd,".",O_RDONLY|O_DIRECTORY);CHECK(dir>=0);
    file=openat(dir,"survivor",O_CREAT|O_RDWR,0600);CHECK(file>=0&&write(file,"alive",5)==5);
    CHECK(fchdir(dir)==0&&close(fs)==0&&close(mfd)==0&&close(dir)==0);
    CHECK(sleep(2)==0&&lseek(file,0,SEEK_SET)==0);memset(data,0,sizeof(data));
    CHECK(read(file,data,sizeof(data))==5&&!strcmp(data,"alive"));CHECK(close(file)==0);
    file=open("survivor",O_RDONLY);CHECK(file>=0&&close(file)==0&&chdir("/")==0);
    puts("LINUX_MOUNTAPI_DETACHED_LIFETIME_PASS");
    fs=context();CHECK(fs>=0&&config(fs,FSCONFIG_SET_STRING,"size","1m")==0);
    CHECK(config(fs,FSCONFIG_SET_STRING,"nr_inodes","32")==0&&config(fs,FSCONFIG_CMD_CREATE,NULL,NULL)==0);
    mfd=detached(fs);CHECK(mfd>=0);
    file=openat(mfd,"quota",O_CREAT|O_RDWR,0600);CHECK(file>=0);
    char block[4096]={};size_t bytes=0;ssize_t n;
    do{n=write(file,block,sizeof(block));if(n>0)bytes+=(size_t)n;}while(n>0&&bytes<=2*1024*1024);
    CHECK(n==-1&&errno==ENOSPC&&bytes>0&&bytes<=1024*1024&&close(file)==0);
    int files=0;
    for(;files<64;files++){
        CHECK(snprintf(path,sizeof(path),"inode-%d",files)>0);
        file=openat(mfd,path,O_CREAT|O_EXCL|O_RDWR,0600);
        if(file<0)break;
        CHECK(close(file)==0);
    }
    CHECK(file==-1&&errno==ENOSPC&&files>0&&files<32);
    CHECK(close(fs)==0&&close(mfd)==0);
    puts("LINUX_MOUNTAPI_QUOTAS_PRIVILEGE_PASS");
    for(int i=0;i<20;i++){
        fs=context();CHECK(fs>=0&&config(fs,FSCONFIG_SET_STRING,"size","64k")==0);
        CHECK(config(fs,FSCONFIG_CMD_CREATE,NULL,NULL)==0);
        if(i&1){mfd=detached(fs);CHECK(mfd>=0&&close(mfd)==0);}
        CHECK(close(fs)==0);
    }
    puts("LINUX_MOUNTAPI_CONTEXT_CLEANUP_PASS");
    CHECK(umount("/proc")==0&&umount("/tmp")==0);
    puts("LINUX_MOUNTAPI_PASS");return 0;
}
