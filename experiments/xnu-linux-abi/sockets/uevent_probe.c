#include <stdint.h>

static long call(long nr,long a,long b,long c,long d,long e,long f)
{
    register long x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c;
    register long x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=nr;
    __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");
    return x0;
}
#define S(n,a,b,c,d,e,f) call(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f))
#define CHECK(expr) do { if(!(expr)){const char failure[]="UEVENT failed: " #expr "\n"; S(64,2,failure,sizeof(failure)-1,0,0,0); return 1;} }while(0)
struct address {uint16_t family,pad;uint32_t port,groups;};
struct event {uint32_t events,pad;uint64_t data;};
struct iovec {void *base;uint64_t len;};
struct message {void *name;uint32_t namelen,pad;struct iovec *iov;uint64_t count;void *control;uint64_t capacity;uint32_t flags,pad2;};
struct credentials {uint64_t len;int32_t level,type,pid;uint32_t uid,gid,pad;};
struct filter_insn {uint16_t code;uint8_t yes,no;uint32_t const_value;};
struct filter_program {uint16_t count;uint16_t pad[3];struct filter_insn *instructions;};

static int probe(void)
{
    long fd=S(198,16,0x80803,15,0,0,0),second=S(198,16,0x80802,15,0,0,0);
    CHECK(fd>=0&&second>=0);
    CHECK(S(25,fd,1,0,0,0,0)==1&&(S(25,fd,3,0,0,0,0)&0x800));
    uint32_t value=0,size=sizeof(value),on=1;
    CHECK(S(209,fd,1,3,&value,&size,0)==0&&value==3);
    CHECK(S(209,fd,1,38,&value,&size,0)==0&&value==15);
    CHECK(S(209,fd,1,39,&value,&size,0)==0&&value==16);
    CHECK(S(208,fd,1,16,&on,sizeof(on),0)==0);
    CHECK(S(208,fd,1,2,&on,sizeof(on),0)==0);
    CHECK(S(209,fd,1,2,&value,&size,0)==0&&value==1);
    struct address local={.family=16,.groups=1};
    CHECK(S(200,fd,&local,sizeof(local),0,0,0)==0);
    size=sizeof(local);
    CHECK(S(204,fd,&local,&size,0,0,0)==0&&size==sizeof(local)&&local.family==16&&local.groups==1&&local.port);
    CHECK(S(200,second,&local,sizeof(local),0,0,0)==-98);
    local.port=0;local.groups=2;
    CHECK(S(200,second,&local,sizeof(local),0,0,0)==0);
    size=sizeof(value);
    CHECK(S(209,fd,270,9,&value,&size,0)==0&&size==sizeof(value)&&value==1);
    uint32_t group=1;
    CHECK(S(208,fd,270,2,&group,sizeof(group),0)==0);
    CHECK(S(209,fd,270,9,&value,&size,0)==0&&value==0);
    CHECK(S(208,fd,270,1,&group,sizeof(group),0)==0);

    long epoll=S(20,0,0,0,0,0,0);
    struct event interest={.events=1,.data=112};
    CHECK(epoll>=0&&S(21,epoll,1,fd,&interest,0,0)==0);
    struct address source={0};char payload[256];
    struct credentials creds={0};struct iovec iov={payload,sizeof(payload)};
    struct message msg={&source,sizeof(source),0,&iov,1,&creds,sizeof(creds),0,0};
    CHECK(S(212,fd,&msg,0,0,0,0)==-11);
    struct filter_insn reject[]={{.code=0x06,.const_value=0}};
    struct filter_program program={.count=1,.instructions=reject};
    CHECK(S(208,fd,1,26,&program,sizeof(program),0)==0);
    struct filter_insn bad[]={{0x15,2,0,0},{0x06,0,0,0}};
    program.count=2;program.instructions=bad;
    CHECK(S(208,fd,1,26,&program,sizeof(program),0)==-22);
#ifdef RDXNU_CPU_EVENT
    CHECK(S(40,"sysfs","/unused","sysfs",0,0,0)==0);
    long trigger=S(56,-100,"/unused/devices/system/cpu/cpu0/uevent",1,0,0,0);
    CHECK(trigger>=0);
    CHECK(S(64,trigger,"invalid",7,0,0,0)==-22);
    CHECK(S(64,trigger,"change\n",7,0,0,0)==7);
    CHECK(S(212,fd,&msg,0,0,0,0)==-11);
#endif
    CHECK(S(208,fd,1,27,&on,sizeof(on),0)==0);
    struct filter_insn accept[]={
        {0x20,0,0,0}, {0x15,0,1,0x6368616e}, {0x06,0,0,UINT32_MAX}, {0x06,0,0,0}
    };
    program.count=4;program.instructions=accept;
    CHECK(S(208,fd,1,26,&program,sizeof(program),0)==0);
#ifdef RDXNU_CPU_EVENT
    CHECK(S(64,trigger,"change\n",7,0,0,0)==7&&S(57,trigger,0,0,0,0,0)==0);
    struct event ready={0};
    CHECK(S(22,epoll,&ready,1,1000,0,0)==1&&(ready.events&1)&&ready.data==112);
    CHECK(S(212,fd,&msg,0,0,0,0)>0);
    CHECK(msg.namelen==sizeof(source)&&source.family==16&&source.port==0&&source.groups==1);
    CHECK(creds.len==28&&creds.level==1&&creds.type==2&&creds.pid==0&&creds.uid==0&&creds.gid==0);
    const char prefix[]="change@/devices/system/cpu/cpu0";
    for(unsigned i=0;i<sizeof(prefix);i++)CHECK(payload[i]==prefix[i]);
    CHECK(S(212,second,&msg,0,0,0,0)==-11);
    CHECK(S(39,"/unused",0,0,0,0,0)==0);
#endif
    CHECK(S(57,epoll,0,0,0,0,0)==0&&S(57,second,0,0,0,0,0)==0&&S(57,fd,0,0,0,0,0)==0);
    const char pass[]="LINUX_UEVENT_MONITOR_PASS\n";
    CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);
    return 0;
}
void _start(void){S(94,probe(),0,0,0,0,0);for(;;){}}
