/* Native Apple display/HID frontend for the Linux devpts/Bash session. */
#include <IOKit/IOKitLib.h>
#include <IOSurface/IOSurface.h>
#include <CoreGraphics/CGGeometry.h>
#include <dlfcn.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include "../../../src/chooser_font.h"
#include <IOKit/hid/IOHIDManager.h>
#include <sys/resource.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <limits.h>
#include <net/if.h>
#include <sys/attr.h>
#include <sys/ioctl.h>
#include <uuid/uuid.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include "screen.h"
#include "keyboard.h"
typedef void *Connection;
static void number(CFMutableDictionaryRef d, CFStringRef key, int64_t value)
{
    CFNumberRef n=CFNumberCreate(NULL,kCFNumberSInt64Type,&value);
    CFDictionarySetValue(d,key,n); CFRelease(n);
}
static size_t dimension(io_service_t service,CFStringRef key)
{
    CFTypeRef property=IORegistryEntryCreateCFProperty(service,key,NULL,0);
    int64_t value=0;
    if(property && CFGetTypeID(property)==CFNumberGetTypeID()) CFNumberGetValue(property,kCFNumberSInt64Type,&value);
    if(property) CFRelease(property);
    return value>0 && value<=8192 ? (size_t)value : 0;
}

static struct rd_screen screen;
static struct rd_keyboard keyboard;
static char pending[65536];static size_t queued;
static pthread_mutex_t input_mutex=PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t stop;
static void stop_console(int sig){(void)sig;stop=1;}
int rd_hid_event_start(void (*)(unsigned,int));
void rd_hid_event_stop(void);
static void deliver_key(unsigned usage,int down)
{
 pthread_mutex_lock(&input_mutex);
 char bytes[8];unsigned n=rd_keyboard_key(&keyboard,usage,down,bytes);
 if(n>sizeof(pending)-queued){fputs("TTY_INPUT_QUEUE_FULL\n",stderr);stop=1;pthread_mutex_unlock(&input_mutex);return;}
 memcpy(pending+queued,bytes,n);queued+=n;
 pthread_mutex_unlock(&input_mutex);
}
static void key(void *context,IOReturn result,void *sender,IOHIDValueRef value)
{
 (void)context;(void)sender;if(result)return;IOHIDElementRef element=IOHIDValueGetElement(value);
 if(IOHIDElementGetUsagePage(element)!=7)return;
 deliver_key(IOHIDElementGetUsage(element),IOHIDValueGetIntegerValue(value)!=0);
}
static const uint32_t colors[]={0xff101820,0xffd75f5f,0xff5faf5f,0xffd7af5f,0xff5f87d7,0xffaf87d7,0xff5fafaf,0xffd7d7d7,
 0xff808080,0xffff8787,0xff87d787,0xffffd787,0xff87afff,0xffd7afff,0xff87d7d7,0xffffffff,0xff101820};
static void render(uint32_t *pixels,size_t width,size_t height,size_t stride)
{
 for(size_t y=0;y<height;y++)for(size_t x=0;x<width;x++)pixels[y*stride+x]=colors[16];
 for(unsigned row=0;row<screen.rows;row++)for(unsigned col=0;col<screen.cols;col++){
  struct rd_cell cell=screen.cells[row][col];size_t x=24+col*16,y=24+row*28;
  uint32_t fg=colors[cell.fg],bg=colors[cell.bg];if(screen.cursor&&row==screen.y&&col==screen.x){uint32_t swap=fg;fg=bg;bg=swap;}
  for(size_t dy=0;dy<28;dy++)for(size_t dx=0;dx<16;dx++)pixels[(y+dy)*stride+x+dx]=bg;
  if(cell.ch>=CHOOSER_FONT_FIRST&&cell.ch<=CHOOSER_FONT_LAST){const unsigned char *glyph=chooser_font8x13[cell.ch-CHOOSER_FONT_FIRST];
   for(size_t gy=0;gy<13;gy++)for(size_t gx=0;gx<8;gx++)if(glyph[12-gy]&(0x80>>gx))
    for(size_t dy=0;dy<2;dy++)for(size_t dx=0;dx<2;dx++)pixels[(y+gy*2+dy)*stride+x+gx*2+dx]=fg;}
 }
}
static int cleanup_mounts(const char *root){
 static const char *targets[]={"/sys/fs/cgroup","/dev/pts","/dev/shm","/run","/tmp","/sys","/proc","/dev"};
 for(size_t i=0;i<sizeof(targets)/sizeof(targets[0]);i++){
  char path[PATH_MAX];if(snprintf(path,sizeof(path),"%s%s",root,targets[i])>=(int)sizeof(path))return -1;
  unsigned layer;for(layer=0;layer<32;layer++){
  struct statfs fs;if(statfs(path,&fs)){if(errno==ENOENT)break;perror("TTY_CONSOLE_STATFS_ERROR");return -1;}
  if(strcmp(fs.f_fstypename,"rdprocfs")&&strcmp(fs.f_fstypename,"tmpfs")&&strcmp(fs.f_fstypename,"rdsysfs")&&strcmp(fs.f_fstypename,"rddevfs")&&strcmp(fs.f_fstypename,"rddevpts")&&strcmp(fs.f_fstypename,"rdcgroup"))break;
  char parent[PATH_MAX];strlcpy(parent,path,sizeof(parent));char *slash=strrchr(parent,'/');if(!slash)return -1;*slash=0;
  struct statfs above;if(statfs(parent,&above)){perror("TTY_CONSOLE_PARENT_STATFS_ERROR");return -1;}
  /* /sys/fs/cgroup can be an ordinary directory on sysfs. Only unmount
   * an actual filesystem boundary, rather than the containing filesystem. */
  if(!memcmp(&fs.f_fsid,&above.f_fsid,sizeof(fs.f_fsid)))break;
  printf("TTY_CONSOLE_RUNTIME_MOUNT path=%s type=%s fsid=%d:%d flags=%x\n",targets[i],fs.f_fstypename,fs.f_fsid.val[0],fs.f_fsid.val[1],fs.f_flags);
  if(unmount(path,MNT_FORCE)){perror("TTY_CONSOLE_UNMOUNT_ERROR");return -1;}
  }
  if(layer==32){fputs("RUNTIME_MOUNT_STACK_LIMIT\n",stderr);return -1;}
 }
 return 0;
}
int main(int argc,char **argv)
{
    setbuf(stdout,NULL);
    bool systemd=argc>=4&&!strcmp(argv[3],"--systemd");
    const char *network=argc==6&&systemd&&!strcmp(argv[4],"--network-interface")?argv[5]:NULL;
    if (argc!=3 && !(systemd && argc==4) &&
        !(network && network[0] && strlen(network)<IFNAMSIZ)) return 1;
    int hv=0;size_t n=sizeof(hv);struct utsname u;
    if(strcmp(argv[1],"/Library/RDXNU/arch-root") || geteuid() || sysctlbyname("kern.hv_vmm_present",&hv,&n,NULL,0) || hv!=1 ||
       uname(&u) || !strstr(u.version,"ARM64_VMAPPLE")) return 1;
    if(systemd){int gate=0;size_t bytes=sizeof(gate);if(sysctlbyname("kern.rdxnu_linux_vfork",&gate,&bytes,NULL,0)||gate!=1){fputs("TTY_SYSTEMD_SPAWN_GATE_REQUIRED\n",stderr);return 1;}}
    if(systemd){int gate=0;size_t size=sizeof(gate);if(sysctlbyname("kern.rdxnu_linux_vfork",&gate,&size,NULL,0)||gate!=1){fputs("TTY_SYSTEMD_SPAWN_GATE_REQUIRED\n",stderr);return 1;}}
    uuid_t expected;struct attrlist request={.bitmapcount=ATTR_BIT_MAP_COUNT,.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID};
    struct {uint32_t bytes;uuid_t value;} volume={0};struct statfs rootfs;
    if(uuid_parse(argv[2],expected)||getattrlist(argv[1],&request,&volume,sizeof(volume),0)||volume.bytes!=sizeof(volume)||
       uuid_compare(expected,volume.value)||statfs(argv[1],&rootfs)||strcmp(rootfs.f_fstypename,"apfs")||
       (rootfs.f_flags&MNT_IGNORE_OWNERSHIP)){fputs("TTY_ROOT_VOLUME_GUARD_FAILED\n",stderr);return 2;}
    io_service_t service=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching("AppleParavirtDisplay"));
    if(!service) return 2;
    size_t width=dimension(service,CFSTR("DisplayWidth")),height=dimension(service,CFSTR("DisplayHeight"));
    if(!width || !height) return 3;
    void *lib=dlopen("/System/Library/PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer",RTLD_NOW);
    if(!lib) return 4;
    kern_return_t (*open_display)(io_service_t,task_port_t,unsigned,Connection *)=dlsym(lib,"IOMobileFramebufferOpen");
    kern_return_t (*begin)(Connection,int *)=dlsym(lib,"IOMobileFramebufferSwapBegin");
    kern_return_t (*layer)(Connection,int,IOSurfaceRef,CGRect,CGRect,int)=dlsym(lib,"IOMobileFramebufferSwapSetLayer");
    kern_return_t (*end)(Connection)=dlsym(lib,"IOMobileFramebufferSwapEnd");
    if(!open_display || !begin || !layer || !end) return 5;
    Connection connection=NULL;kern_return_t kr=open_display(service,mach_task_self(),0,&connection);IOObjectRelease(service);
    printf("CONSOLE_DISPLAY_OPEN kr=0x%x width=%zu height=%zu\n",kr,width,height);
    if(kr || !connection) return 6;
    CFMutableDictionaryRef props=CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    number(props,kIOSurfaceWidth,width);number(props,kIOSurfaceHeight,height);
    /* IOSurface chooses a device-compatible row stride and allocation size.
     * The VM display can resize to widths that are not naturally aligned. */
    number(props,kIOSurfaceBytesPerElement,4);number(props,kIOSurfacePixelFormat,0x42475241);
    IOSurfaceRef surface=IOSurfaceCreate(props);
    if(!surface) return 7;
    CFRelease(surface);

    if(width<64||height<80)return 8;
    rd_screen_init(&screen,(unsigned)((width-48)/16),(unsigned)((height-48)/28));
    const char banner[]="RDXNU / Arch Linux on XNU\r\n\r\n";rd_screen_write(&screen,banner,sizeof(banner)-1);
    int lock=open("/Library/RDXNU/tty-session.lock",O_RDWR|O_CREAT|O_CLOEXEC,0600);if(lock<0||flock(lock,LOCK_EX|LOCK_NB))return 9;
    int input[2],output[2],config[2]={-1,-1};
    if(systemd){
        int master=posix_openpt(O_RDWR|O_NOCTTY|O_CLOEXEC);
        if(master<0||grantpt(master)||unlockpt(master))return 10;
        char *name=ptsname(master);int slave=name?open(name,O_RDWR|O_NOCTTY|O_CLOEXEC):-1;
        if(slave<0)return 10;
        struct winsize size={.ws_row=(unsigned short)screen.rows,.ws_col=(unsigned short)screen.cols};
        if(ioctl(slave,TIOCSWINSZ,&size))return 10;
        input[0]=dup(slave);input[1]=master;output[0]=dup(master);output[1]=slave;
        if(input[0]<0||output[0]<0)return 10;
    }else if(pipe(input)||pipe(output)||pipe(config))return 10;
    signal(SIGPIPE,SIG_IGN);signal(SIGTERM,stop_console);signal(SIGINT,stop_console);
    pid_t child=fork();if(child<0)return 11;
    if(!child){
        close(input[1]);close(output[0]);close(config[1]);
        /* Move all sources above the destination range before remapping. */
        int in=fcntl(input[0],F_DUPFD_CLOEXEC,10),out=fcntl(output[1],F_DUPFD_CLOEXEC,10),cfg=systemd?-1:fcntl(config[0],F_DUPFD_CLOEXEC,10);
        if(in<0||out<0||(!systemd&&cfg<0)||dup2(in,0)<0||dup2(out,1)<0||dup2(out,2)<0||(!systemd&&dup2(cfg,3)<0))_exit(120);
        if(systemd)close(3);
        for(int fd=4;fd<256;fd++)close(fd);
        struct rlimit core={0,0};uint32_t command=systemd?2:1;uint64_t domain=0;size_t size=sizeof(domain);
        if(setrlimit(RLIMIT_CORE,&core)||setsid()<0||chroot(argv[1])||chdir("/")||sysctlbyname("kern.rdxnu_linux_domain",&domain,&size,&command,sizeof(command)))_exit(121);
        if (network && sysctlbyname("kern.rdxnu_linux_network_interface",NULL,NULL,
            (void *)network,strlen(network)+1)) {
            perror("TTY_SESSION_NETWORK_ASSIGNMENT_ERROR");
            _exit(121);
        }
        char *shell_args[]={"/usr/bin/rdxnu-tty-live",NULL};
        char *init_args[]={"/usr/lib/systemd/systemd","--system","--unit=rdxnu-installer.target","--log-target=console","--log-level=info","--log-color=no",NULL};
        char **args=systemd?init_args:shell_args,*env[]={NULL};execve(args[0],args,env);perror("TTY_SESSION_EXEC_ERROR");_exit(122);
    }
    close(input[0]);close(output[1]);close(config[0]);unsigned short size[4]={(unsigned short)screen.rows,(unsigned short)screen.cols,0,0};
    if(!systemd){if(write(config[1],size,sizeof(size))!=sizeof(size)){kill(child,SIGKILL);waitpid(child,NULL,0);cleanup_mounts(argv[1]);return 12;}close(config[1]);}
    fcntl(input[1],F_SETFL,O_NONBLOCK);fcntl(output[0],F_SETFL,O_NONBLOCK);
    IOHIDManagerRef hid=IOHIDManagerCreate(kCFAllocatorDefault,kIOHIDOptionsTypeNone);if(!hid){kill(child,SIGKILL);waitpid(child,NULL,0);cleanup_mounts(argv[1]);return 13;}
    CFMutableDictionaryRef match=CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    number(match,CFSTR("DeviceUsagePage"),1);number(match,CFSTR("DeviceUsage"),6);IOHIDManagerSetDeviceMatching(hid,match);CFRelease(match);
    IOHIDManagerRegisterInputValueCallback(hid,key,NULL);IOHIDManagerScheduleWithRunLoop(hid,CFRunLoopGetCurrent(),kCFRunLoopDefaultMode);
    IOReturn opened=IOHIDManagerOpen(hid,kIOHIDOptionsTypeNone);printf("TTY_HID_OPEN kr=0x%x\n",opened);
    CFSetRef devices=IOHIDManagerCopyDevices(hid);long device_count=devices?CFSetGetCount(devices):0L;printf("TTY_HID_DEVICES=%ld\n",device_count);if(devices)CFRelease(devices);
    if(opened||!device_count){
        IOHIDManagerUnscheduleFromRunLoop(hid,CFRunLoopGetCurrent(),kCFRunLoopDefaultMode);IOHIDManagerClose(hid,kIOHIDOptionsTypeNone);CFRelease(hid);hid=NULL;
        if(rd_hid_event_start(deliver_key))stop=1;
    }bool dirty=true,reaped=false;int status=0;IOSurfaceRef presented=NULL;
    printf("TTY_CONSOLE_SESSION pid=%d rows=%u cols=%u mode=%s\n",child,screen.rows,screen.cols,systemd?"systemd":"shell");
    while(!stop){
        CFRunLoopRunInMode(kCFRunLoopDefaultMode,0.016,true);
        pthread_mutex_lock(&input_mutex);
        if(queued){ssize_t n=write(input[1],pending,queued);if(n>0){queued-=n;memmove(pending,pending+n,queued);}else if(errno!=EAGAIN&&errno!=EINTR)stop=1;}
        pthread_mutex_unlock(&input_mutex);
        char bytes[8192];ssize_t n;while((n=read(output[0],bytes,sizeof(bytes)))>0){rd_screen_write(&screen,bytes,n);(void)write(1,bytes,n);dirty=true;}
        if(waitpid(child,&status,WNOHANG)==child){reaped=true;stop=1;}
        if(dirty){
            /* A fresh surface per changed frame prevents writing a surface
             * that the display driver may still be scanning out. */
            IOSurfaceRef next=IOSurfaceCreate(props);if(!next)break;
            kr=IOSurfaceLock(next,0,NULL);if(kr){CFRelease(next);break;}
            uint32_t *pixels=IOSurfaceGetBaseAddress(next);if(!pixels){IOSurfaceUnlock(next,0,NULL);CFRelease(next);break;}size_t stride=IOSurfaceGetBytesPerRow(next)/4;
            if(IOSurfaceGetBytesPerElement(next)!=4||stride<width||IOSurfaceGetAllocSize(next)<IOSurfaceGetBytesPerRow(next)*height){
                IOSurfaceUnlock(next,0,NULL);CFRelease(next);fputs("TTY_SURFACE_LAYOUT_INVALID\n",stderr);break;
            }
            if(!presented)printf("TTY_SURFACE_LAYOUT width=%zu height=%zu row_bytes=%zu allocation=%zu row_alignment=%zu\n",width,height,IOSurfaceGetBytesPerRow(next),IOSurfaceGetAllocSize(next),IOSurfaceGetPropertyAlignment(kIOSurfaceBytesPerRow));
            render(pixels,width,height,stride);IOSurfaceUnlock(next,0,NULL);int token=0;CGRect bounds=CGRectMake(0,0,width,height);
            kr=begin(connection,&token);if(!kr)kr=layer(connection,0,next,bounds,bounds,0);if(!kr)kr=end(connection);
            if(kr){CFRelease(next);fprintf(stderr,"TTY_DISPLAY_ERROR=0x%x\n",kr);break;}
            if(!presented)puts("TTY_CONSOLE_DISPLAY_READY");
            if(presented)CFRelease(presented);presented=next;dirty=false;
        }
    }
    if(hid){IOHIDManagerUnscheduleFromRunLoop(hid,CFRunLoopGetCurrent(),kCFRunLoopDefaultMode);IOHIDManagerClose(hid,kIOHIDOptionsTypeNone);CFRelease(hid);}rd_hid_event_stop();
    close(input[1]);if(!reaped){kill(child,SIGKILL);while(waitpid(child,&status,0)<0&&errno==EINTR){}}
    char tail[8192];ssize_t tail_size;while((tail_size=read(output[0],tail,sizeof(tail)))>0)(void)write(1,tail,tail_size);close(output[0]);
    if(presented)CFRelease(presented);CFRelease(props);
    if(cleanup_mounts(argv[1]))return 16;
    printf("TTY_CONSOLE_EXIT status=%d\n",status);return WIFEXITED(status)&&WEXITSTATUS(status)==0?0:1;
}
