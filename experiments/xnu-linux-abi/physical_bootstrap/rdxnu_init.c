/* Native process 1 for the isolated T6020 DEVELOPMENT collection.
 *
 * This launcher has no host disk-number assumption.  It resolves a pinned APFS
 * volume UUID through IOKit, mounts the matching volume, validates the deployed
 * Arch root, then starts the original systemd ELF in a Linux domain.  The
 * parent remains native process 1 and reports an exited child instead of
 * returning to XNU.  See README.md before staging: dyld and mount_apfs runtime
 * closure on the tiny System volume is not yet proven.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>
#include <uuid/uuid.h>

#define HANDOFF "/rdxnu/physical-root-handoff.conf"
#define ROOT "/rdxnu/arch-root"
#define ARCH_DEV ROOT "/dev"
#define MARKER ROOT "/.rdxnu-root-deployment.json"
#define STATUS ROOT "/.rdxnu-boot-status"
#define CONTAINER "71CB02F7-8FE9-453F-85EA-C6E801ADF9EE"
#define ARCHIVE "647f73a696cfd7a0c364303ee383ba22a92dea1e0db0c95e5c4b0a636cc181ae"
#define SYSTEMD_HASH "004fff95f0c063820367d1f2276f7034604735b4e177a5c38d3ddb02a44139c2"
#define INTERP_HASH "b1f2738bdb51e6419d7062f96c8a44bd68853698dc5ac624fa6ca9f9b03d456d"
#define BASH_HASH "d120d580a7fa09f22742a9648b836c32cdd321d56b0fd622f18016b092ffa3a1"

struct handoff { char volume[37]; };
struct volume { char bsd[32]; bool case_sensitive; };
static int console_fd = -1;

static void report(const char *stage, const char *fmt, ...)
{
    char message[512];
    int n = snprintf(message, sizeof(message), "RDXNU_INIT %s ", stage);
    if (n < 0 || (size_t)n >= sizeof(message)) return;
    va_list args; va_start(args, fmt);
    int written = vsnprintf(message+n, sizeof(message)-(size_t)n, fmt, args);
    va_end(args);
    if (written < 0) return;
    size_t len = strnlen(message, sizeof(message)-2);
    message[len++] = '\n'; message[len] = 0;
    (void)write(STDERR_FILENO, message, len);
    if (console_fd >= 0 && console_fd != STDERR_FILENO)
        (void)write(console_fd, message, len);
}

static bool uuid(const char *value)
{
    if (strlen(value) != 36) return false;
    for (size_t i=0;i<36;i++) {
        if (i==8 || i==13 || i==18 || i==23) { if (value[i]!='-') return false; }
        else if (!((value[i]>='0'&&value[i]<='9') ||
                   (value[i]>='A'&&value[i]<='F'))) return false;
    }
    return true;
}

static bool read_regular(const char *path, char *buffer, size_t capacity, bool root_owned)
{
    int fd = open(path, O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat st;
    bool valid = !fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size>0 &&
        st.st_size<(off_t)capacity && (!root_owned ||
            (st.st_uid==0 && !(st.st_mode & (S_IWGRP|S_IWOTH))));
    ssize_t got = valid ? read(fd,buffer,(size_t)st.st_size) : -1;
    close(fd);
    if (!valid || got!=st.st_size) return false;
    buffer[got] = 0;
    return true;
}

static bool parse_handoff(const char *path, struct handoff *out, bool root_owned)
{
    char data[512];
    if (!read_regular(path,data,sizeof(data),root_owned)) return false;
    const char *prefixes[] = {"RDXNU_ARCH_ROOT_V1", "container_uuid=",
        "volume_uuid=", "mount_path=", "archive_sha256="};
    char *at=data;
    for (size_t i=0;i<5;i++) {
        char *end=strchr(at,'\n');
        if (!end) return false;
        *end=0;
        if (i==0) { if (strcmp(at,prefixes[i])) return false; }
        else {
            size_t len=strlen(prefixes[i]);
            if (strncmp(at,prefixes[i],len)) return false;
            const char *value=at+len;
            if (i==1 && strcmp(value,CONTAINER)) return false;
            if (i==2) {
                if (!uuid(value)) return false;
                memcpy(out->volume,value,37);
            }
            if (i==3 && strcmp(value,ROOT)) return false;
            if (i==4 && strcmp(value,ARCHIVE)) return false;
        }
        at=end+1;
    }
    return *at==0;
}

static bool property_string(io_registry_entry_t entry, CFStringRef key,
    char *out, size_t size)
{
    CFTypeRef value=IORegistryEntryCreateCFProperty(entry,key,kCFAllocatorDefault,0);
    bool ok=value && CFGetTypeID(value)==CFStringGetTypeID() &&
        CFStringGetCString((CFStringRef)value,out,(CFIndex)size,kCFStringEncodingUTF8);
    if (value) CFRelease(value);
    return ok;
}

static bool container_matches(io_registry_entry_t volume)
{
    io_registry_entry_t current=volume;
    IOObjectRetain(current);
    bool found=false;
    for (int depth=0;depth<12;depth++) {
        io_registry_entry_t parent=IO_OBJECT_NULL;
        if (IORegistryEntryGetParentEntry(current,kIOServicePlane,&parent)!=KERN_SUCCESS) break;
        IOObjectRelease(current);current=parent;
        io_name_t name={0};
        if (IOObjectGetClass(current,name)!=KERN_SUCCESS) break;
        if (!strcmp(name,"AppleAPFSContainer")) {
            char value[64];
            found=property_string(current,CFSTR("UUID"),value,sizeof(value)) &&
                !strcmp(value,CONTAINER);
            break;
        }
    }
    IOObjectRelease(current);
    return found;
}

static bool volume_by_uuid(const char *target, struct volume *out)
{
    io_iterator_t iterator=IO_OBJECT_NULL;
    CFMutableDictionaryRef matching=IOServiceMatching("AppleAPFSVolume");
    if (!matching || IOServiceGetMatchingServices(kIOMainPortDefault,matching,&iterator)!=KERN_SUCCESS)
        return false;
    int count=0;
    io_service_t service;
    while ((service=IOIteratorNext(iterator))) {
        char value[64],bsd[32];
        if (property_string(service,CFSTR("UUID"),value,sizeof(value)) &&
            !strcmp(value,target) &&
            property_string(service,CFSTR("BSD Name"),bsd,sizeof(bsd)) &&
            !strncmp(bsd,"disk",4) && strspn(bsd+4,"0123456789s")==strlen(bsd+4) &&
            container_matches(service)) {
            CFTypeRef cs=IORegistryEntryCreateCFProperty(service,CFSTR("CaseSensitive"),
                kCFAllocatorDefault,0);
            if (cs && CFGetTypeID(cs)==CFBooleanGetTypeID()) {
                snprintf(out->bsd,sizeof(out->bsd),"%s",bsd);
                out->case_sensitive=CFBooleanGetValue((CFBooleanRef)cs);
                count++;
            }
            if (cs) CFRelease(cs);
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(iterator);
    return count==1;
}

static bool json_string(const char *json, const char *key, const char *expected)
{
    char needle[80];
    if (snprintf(needle,sizeof(needle),"\"%s\"",key)>=(int)sizeof(needle)) return false;
    const char *at=strstr(json,needle);
    if (!at || strstr(at+strlen(needle),needle)) return false;
    at+=strlen(needle);
    while (*at==' '||*at=='\n'||*at=='\r'||*at=='\t') at++;
    if (*at++!=':') return false;
    while (*at==' '||*at=='\n'||*at=='\r'||*at=='\t') at++;
    if (*at++!='"') return false;
    size_t n=strlen(expected);
    return !strncmp(at,expected,n) && at[n]=='"';
}

static bool json_integer(const char *json, const char *key, unsigned expected)
{
    char needle[80];
    if (snprintf(needle,sizeof(needle),"\"%s\"",key)>=(int)sizeof(needle)) return false;
    const char *at=strstr(json,needle);
    if (!at || strstr(at+strlen(needle),needle)) return false;
    at+=strlen(needle);
    while (*at==' '||*at=='\n'||*at=='\r'||*at=='\t') at++;
    if (*at++!=':') return false;
    while (*at==' '||*at=='\n'||*at=='\r'||*at=='\t') at++;
    char *end=NULL;
    unsigned long found=strtoul(at,&end,10);
    return end!=at && found==expected && (*end==','||*end=='}'||*end==' '||*end=='\n');
}

static bool marker_matches(const struct handoff *h, const char *path, bool root_owned)
{
    char json[8192];
    if (!read_regular(path,json,sizeof(json),root_owned)) return false;
    return json_integer(json,"schema",1) &&
        json_string(json,"state","deployed") &&
        json_string(json,"volume_uuid",h->volume) &&
        json_string(json,"container_uuid",CONTAINER) &&
        json_string(json,"boot_mountpoint",ROOT) &&
        json_string(json,"archive_sha256",ARCHIVE) &&
        json_integer(json,"package_database_count",172) &&
        json_integer(json,"required_files_verified",20);
}

static bool sha256_file(const char *path, const char *expected)
{
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return false;
    struct stat st;
    if (fstat(fd,&st) || !S_ISREG(st.st_mode) || !(st.st_mode & 0111)) {
        close(fd);return false;
    }
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    unsigned char bytes[16384],digest[CC_SHA256_DIGEST_LENGTH];
    ssize_t n;
    while ((n=read(fd,bytes,sizeof(bytes)))>0) CC_SHA256_Update(&ctx,bytes,(CC_LONG)n);
    close(fd);
    if (n<0) return false;
    CC_SHA256_Final(digest,&ctx);
    char hex[CC_SHA256_DIGEST_LENGTH*2+1];
    for (size_t i=0;i<sizeof(digest);i++) snprintf(hex+2*i,3,"%02x",digest[i]);
    return !strcmp(hex,expected);
}

static bool root_binaries_match(const char *root)
{
    char path[PATH_MAX],link[32];
    if (snprintf(path,sizeof(path),"%s/lib",root)>=(int)sizeof(path)) return false;
    ssize_t n=readlink(path,link,sizeof(link)-1);
    if (n<0 || (size_t)n>=sizeof(link)) return false;
    link[n]=0;
    if (strcmp(link,"usr/lib") ||
        snprintf(path,sizeof(path),"%s/usr/lib/systemd/systemd",root)>=(int)sizeof(path) ||
        !sha256_file(path,SYSTEMD_HASH) ||
        snprintf(path,sizeof(path),"%s/usr/lib/ld-linux-aarch64.so.1",root)>=(int)sizeof(path))
        return false;
    if (!sha256_file(path,INTERP_HASH) ||
        snprintf(path,sizeof(path),"%s/usr/bin/bash",root)>=(int)sizeof(path)) return false;
    return sha256_file(path,BASH_HASH);
}

static bool mounted_from(const char *bsd)
{
    struct statfs here,base;
    if (statfs(ROOT,&here) || statfs("/",&base) ||
        !strcmp(here.f_mntfromname,base.f_mntfromname) ||
        strcmp(here.f_fstypename,"apfs")) return false;
    const char *name=strrchr(here.f_mntfromname,'/');
    name=name?name+1:here.f_mntfromname;
    return !strcmp(name,bsd);
}

static bool mounted_uuid_matches(const char *path, const char *expected)
{
    uuid_t parsed;
    if (uuid_parse(expected,parsed)) return false;
    struct statfs fs;
    if (statfs(path,&fs) || strcmp(fs.f_fstypename,"apfs") ||
        (fs.f_flags & MNT_IGNORE_OWNERSHIP)) return false;
    struct attrlist request={.bitmapcount=ATTR_BIT_MAP_COUNT,
        .volattr=ATTR_VOL_INFO|ATTR_VOL_UUID};
    struct {uint32_t bytes;uuid_t value;} volume={0};
    return !getattrlist(path,&request,&volume,sizeof(volume),0) &&
        volume.bytes==sizeof(volume) && !uuid_compare(parsed,volume.value);
}

static bool character_node(const char *path)
{
    struct stat st;
    return !lstat(path,&st) && S_ISCHR(st.st_mode);
}

static bool devfs_nodes(const char *path)
{
    char node[PATH_MAX];
    struct statfs fs;
    if (statfs(path,&fs) || strcmp(fs.f_fstypename,"devfs")) return false;
    const char *names[]={"console","null","ptmx"};
    for (size_t i=0;i<sizeof(names)/sizeof(names[0]);i++) {
        if (snprintf(node,sizeof(node),"%s/%s",path,names[i])>=(int)sizeof(node) ||
            !character_node(node)) return false;
    }
    return true;
}

/* XNU's bsd_init mounts devfs on /dev before execing process 1, but it
 * ignores mount failure.  The System stub must contain the empty /dev
 * mountpoint; reject a failed kernel mount before using /dev/disk* or ptmx. */
static bool native_devfs_ready(void)
{
    return devfs_nodes("/dev");
}

static bool native_pty_works(void)
{
    int master=posix_openpt(O_RDWR|O_NOCTTY|O_CLOEXEC);
    if (master<0) return false;
    bool ok=false;
    if (!grantpt(master) && !unlockpt(master)) {
        const char *name=ptsname(master);
        int slave=name?open(name,O_RDWR|O_NOCTTY|O_CLOEXEC):-1;
        if (slave>=0) {
            struct termios attributes;
            ok=!tcgetattr(slave,&attributes);
            close(slave);
        }
    }
    close(master);
    return ok;
}

static bool native_console_tty_interface(void)
{
    int fd=open("/dev/console",O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC);
    if (fd<0) return false;
    struct termios attributes;
    bool ok=!tcgetattr(fd,&attributes);
    close(fd);
    return ok;
}

/* The archive's /dev is empty. XNU devfs has independent mount planes, so
 * mount a second native plane for systemd's initial device access. Linux
 * devtmpfs may subsequently mount over it. This physical path is untested. */
static bool arch_devfs_prepare(void)
{
    struct stat st;
    struct statfs rootfs,devfs;
    if (lstat(ARCH_DEV,&st) || !S_ISDIR(st.st_mode) ||
        statfs(ROOT,&rootfs) || statfs(ARCH_DEV,&devfs)) return false;
    if (strcmp(devfs.f_fstypename,"devfs")) {
        if (memcmp(&rootfs.f_fsid,&devfs.f_fsid,sizeof(rootfs.f_fsid))) return false;
        if (mount("devfs",ARCH_DEV,MNT_NOSUID,NULL)) return false;
    }
    if (!devfs_nodes(ARCH_DEV) || statfs(ARCH_DEV,&devfs) ||
        !strcmp(devfs.f_mntfromname,rootfs.f_mntfromname)) return false;
    return true;
}

static bool mount_arch(const struct volume *v)
{
    struct stat st;
    if (lstat(ROOT,&st) || !S_ISDIR(st.st_mode)) return false;
    if (mounted_from(v->bsd)) return true;
    struct statfs here,base;
    if (statfs(ROOT,&here) || statfs("/",&base) ||
        strcmp(here.f_mntfromname,base.f_mntfromname)) return false;
    char device[40];
    if (snprintf(device,sizeof(device),"/dev/%s",v->bsd)>=(int)sizeof(device)) return false;
    if (!character_node(device)) {
        struct stat block;
        if (lstat(device,&block) || !S_ISBLK(block.st_mode)) return false;
    }
    pid_t child=fork();
    if (child<0) return false;
    if (!child) {
        execl("/sbin/mount_apfs","mount_apfs",device,ROOT,(char *)NULL);
        _exit(127);
    }
    int status=0;
    while (waitpid(child,&status,0)<0) if (errno!=EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status)==0 && mounted_from(v->bsd);
}

static void status_file(const char *stage)
{
    struct statfs here,base;
    if (statfs(ROOT,&here) || statfs("/",&base) ||
        !strcmp(here.f_mntfromname,base.f_mntfromname) ||
        strcmp(here.f_fstypename,"apfs")) return;
    int fd=open(STATUS,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);
    if (fd<0) return;
    (void)write(fd,stage,strlen(stage));
    (void)write(fd,"\n",1);
    (void)fsync(fd);
    close(fd);
}

static void idle_forever(const char *stage)
{
    report("STOPPED","stage=%s errno=%d",stage,errno);
    status_file(stage);
    for (;;) sleep(60);
}

/* A bounded, original Arch ELF proof before the much larger systemd attempt.
 * command=1 requires no controlling terminal; an EOF pipe supplies stdin.
 * Only the pinned Bash binary's exit 0 and version output can emit PASS. */
static bool arch_bash_version(void)
{
    int input[2],output[2];
    if (pipe(input)) return false;
    if (pipe(output)) {close(input[0]);close(input[1]);return false;}
    pid_t child=fork();
    if (child<0) {
        close(input[0]);close(input[1]);close(output[0]);close(output[1]);
        return false;
    }
    if (!child) {
        close(input[1]);close(output[0]);
        if (dup2(input[0],0)<0 || dup2(output[1],1)<0 || dup2(output[1],2)<0)
            _exit(120);
        if (input[0]>2) close(input[0]);
        if (output[1]>2) close(output[1]);
        if (setsid()<0 || chroot(ROOT) || chdir("/")) _exit(120);
        uint32_t command=1;uint64_t domain=0;size_t size=sizeof(domain);
        if (sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command)) || !domain)
            _exit(121);
        char *args[]={"/usr/bin/bash","--version",NULL};
        char *env[]={"LC_ALL=C",NULL};
        execve(args[0],args,env);
        _exit(122);
    }
    close(input[0]);close(input[1]);close(output[1]);
    char captured[4096]={0};size_t used=0;int status=0;
    struct timespec start,now;
    bool timed_out=clock_gettime(CLOCK_MONOTONIC,&start)!=0;
    pid_t done=0;
    while (!timed_out) {
        struct pollfd pfd={.fd=output[0],.events=POLLIN};
        int ready=poll(&pfd,1,100);
        if (ready>0 && (pfd.revents&POLLIN)) {
            char block[512];ssize_t n=read(output[0],block,sizeof(block));
            if (n>0 && used<sizeof(captured)-1) {
                size_t copy=(size_t)n<sizeof(captured)-1-used?(size_t)n:sizeof(captured)-1-used;
                memcpy(captured+used,block,copy);used+=copy;captured[used]=0;
            }
        }
        done=waitpid(child,&status,WNOHANG);
        if (done==child || (done<0 && errno!=EINTR)) break;
        if (clock_gettime(CLOCK_MONOTONIC,&now) ||
            now.tv_sec-start.tv_sec>=15) timed_out=true;
    }
    if (done!=child) {
        (void)kill(child,SIGKILL);
        while (waitpid(child,&status,0)<0 && errno==EINTR) {}
    }
    /* Bash --version is short. Drain any last bytes after reaping it. */
    int flags=fcntl(output[0],F_GETFL);
    if (flags>=0) (void)fcntl(output[0],F_SETFL,flags|O_NONBLOCK);
    for (;;) {
        char block[512];ssize_t n=read(output[0],block,sizeof(block));
        if (n<=0) break;
        if (used<sizeof(captured)-1) {
            size_t copy=(size_t)n<sizeof(captured)-1-used?(size_t)n:sizeof(captured)-1-used;
            memcpy(captured+used,block,copy);used+=copy;captured[used]=0;
        }
    }
    close(output[0]);
    bool pass=!timed_out && done==child && WIFEXITED(status) &&
        WEXITSTATUS(status)==0 && strstr(captured,"GNU bash")!=NULL;
    if (pass) {
        report("ARCH_ELF_COMMAND_PASS","program=/usr/bin/bash argument=--version exit=0");
        status_file("arch-elf-command-pass");
    } else {
        report("ARCH_ELF_COMMAND_FAILED","program=/usr/bin/bash timeout=%d status=%d bytes=%zu",
            timed_out,status,used);
    }
    return pass;
}

static void launch_systemd(void)
{
    int master=posix_openpt(O_RDWR|O_NOCTTY|O_CLOEXEC);
    if (master<0 || grantpt(master) || unlockpt(master)) idle_forever("pty-open");
    const char *name=ptsname(master);
    int slave=name?open(name,O_RDWR|O_NOCTTY|O_CLOEXEC):-1;
    if (slave<0) idle_forever("pty-slave");
    struct termios attributes;
    if (tcgetattr(slave,&attributes)) idle_forever("pty-termios");
    pid_t child=fork();
    if (child<0) idle_forever("systemd-fork");
    if (!child) {
        close(master);
        if (setsid()<0 || dup2(slave,0)<0 || dup2(slave,1)<0 || dup2(slave,2)<0) _exit(120);
        if (slave>2) close(slave);
        if (chroot(ROOT) || chdir("/")) _exit(120);
        uint32_t command=2;uint64_t domain=0;size_t size=sizeof(domain);
        if (sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command)) || !domain)
            _exit(121);
        char *args[]={"/usr/lib/systemd/systemd","--system","--log-target=console",
            "--log-level=info","--log-color=no",NULL};
        char *env[]={"PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
            "TERM=linux",NULL};
        execve(args[0],args,env);
        _exit(122);
    }
    close(slave);
    report("SYSTEMD_SPAWNED","native_child=%ld",(long)child);
    status_file("systemd-spawned");
    char bytes[4096];int status=0;
    for (;;) {
        struct pollfd pfd={.fd=master,.events=POLLIN};
        if (poll(&pfd,1,1000)>0 && (pfd.revents&POLLIN)) {
            ssize_t n=read(master,bytes,sizeof(bytes));
            if (n>0 && console_fd>=0) (void)write(console_fd,bytes,(size_t)n);
        }
        pid_t done=waitpid(child,&status,WNOHANG);
        if (done==child || (done<0 && errno!=EINTR)) break;
    }
    report("SYSTEMD_EXITED","status=%d exited=%d code=%d signal=%d",status,
        WIFEXITED(status)!=0,WIFEXITED(status)?WEXITSTATUS(status):-1,
        WIFSIGNALED(status)?WTERMSIG(status):0);
    close(master);
    idle_forever("systemd-exited");
}

int main(int argc, char **argv)
{
    if (argc==3 && !strcmp(argv[1],"--check-handoff")) {
        struct handoff h={0};
        if (!parse_handoff(argv[2],&h,false)) return 2;
        printf("RDXNU_INIT_HANDOFF_OK volume_uuid=%s\n",h.volume);
        return 0;
    }
    if (argc==3 && !strcmp(argv[1],"--lookup")) {
        struct handoff h={0};struct volume v={0};
        if (!parse_handoff(argv[2],&h,false)) return 2;
        if (!volume_by_uuid(h.volume,&v)) return 3;
        printf("RDXNU_INIT_VOLUME_OK volume_uuid=%s bsd=%s case_sensitive=%d\n",
            h.volume,v.bsd,v.case_sensitive);
        return v.case_sensitive?0:4;
    }
    if (argc==3 && !strcmp(argv[1],"--check-binaries")) {
        if (!root_binaries_match(argv[2])) return 5;
        puts("RDXNU_INIT_ARCH_BINARIES_OK bash_sha256=d120d580 systemd_sha256=004fff95 interpreter_sha256=b1f2738b");
        return 0;
    }
    if (argc==4 && !strcmp(argv[1],"--check-marker")) {
        struct handoff h={0};
        if (!parse_handoff(argv[3],&h,false) || !marker_matches(&h,argv[2],false)) return 6;
        puts("RDXNU_INIT_MARKER_OK");
        return 0;
    }
    if (argc==4 && !strcmp(argv[1],"--check-mounted")) {
        if (!uuid(argv[3]) || !mounted_uuid_matches(argv[2],argv[3])) return 7;
        puts("RDXNU_INIT_MOUNTED_UUID_OK");
        return 0;
    }
    if (argc==2 && !strcmp(argv[1],"--check-native-devfs")) {
        if (!native_devfs_ready()) return 8;
        puts("RDXNU_INIT_NATIVE_DEVFS_OK console=null=ptmx=char");
        return 0;
    }
    if (argc==3 && !strcmp(argv[1],"--check-devfs-path")) {
        if (!devfs_nodes(argv[2])) return 8;
        puts("RDXNU_INIT_DEVFS_PATH_OK");
        return 0;
    }
    if (argc==2 && !strcmp(argv[1],"--check-native-tty-interfaces")) {
        if (!native_devfs_ready() || !native_pty_works() ||
            !native_console_tty_interface()) return 9;
        puts("RDXNU_INIT_TTY_INTERFACES_OK physical_keyboard_input_unproven");
        return 0;
    }
    if (getpid()!=1 || geteuid()!=0 || (argc!=1 && !(argc==2 && !strcmp(argv[1],"-s"))))
        return 2;
    report("ENTRY","native process 1");
    if (!native_devfs_ready()) idle_forever("native-devfs");
    console_fd=open("/dev/console",O_WRONLY|O_NOCTTY|O_CLOEXEC);
    if (console_fd<0) idle_forever("console-open");
    report("NATIVE_DEVFS_READY","console=null=ptmx=char");
    struct handoff h={0};struct volume v={0};
    if (!parse_handoff(HANDOFF,&h,true)) idle_forever("handoff");
    report("HANDOFF_OK","volume_uuid=%s",h.volume);
    if (!volume_by_uuid(h.volume,&v) || !v.case_sensitive) idle_forever("apfs-uuid");
    report("APFS_UUID_OK","device=%s case_sensitive=1",v.bsd);
    if (!mount_arch(&v) || !mounted_uuid_matches(ROOT,h.volume)) idle_forever("apfs-mount");
    report("APFS_MOUNTED","device=%s path=%s",v.bsd,ROOT);
    if (!marker_matches(&h,MARKER,true) || !root_binaries_match(ROOT)) idle_forever("root-verify");
    report("ARCH_ROOT_VERIFIED","volume_uuid=%s package_count=172",h.volume);
    status_file("arch-root-verified");
    if (!arch_bash_version()) idle_forever("arch-elf-command");
    if (!arch_devfs_prepare()) idle_forever("arch-devfs");
    report("ARCH_DEVFS_READY","path=%s console=null=ptmx=char",ARCH_DEV);
    status_file("arch-devfs-ready");
    launch_systemd();
    idle_forever("unexpected-return");
}
