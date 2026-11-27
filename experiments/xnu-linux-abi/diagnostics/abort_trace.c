#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
static int output=2;
static void text(const char *s){const char *e=s;while(*e)e++;(void)write(output,s,e-s);}
static void hex(uintptr_t v){char s[19]="0x0000000000000000\n";for(int i=17;i>=2;i--){s[i]="0123456789abcdef"[v&15];v>>=4;}(void)write(output,s,19);}
__attribute__((constructor)) static void ready(void){text("ABORT_TRACE_LOADED\n");}
__attribute__((noreturn)) void abort(void){
 output=open("/rdxnu-abort.log",O_WRONLY|O_CREAT|O_TRUNC,0600);
 text("RDXNU_DIAGNOSTIC_ABORT_INTERPOSED\n");
 uintptr_t *frame=__builtin_frame_address(0);uintptr_t base=(uintptr_t)frame;
 for(unsigned i=0;i<24;i++){
  if((uintptr_t)frame<base||(uintptr_t)frame>base+1024*1024||((uintptr_t)frame&15))break;
  uintptr_t pc=frame[1];Dl_info info={0};text("ABORT_PC ");hex(pc);
  if(dladdr((void *)pc,&info)&&info.dli_fname){text(info.dli_fname);text(" OFFSET ");hex(pc-(uintptr_t)info.dli_fbase);}
  uintptr_t *next=(void *)frame[0];if(next<=frame)break;frame=next;
 }
 _exit(206);
}
void log_assert_failed(const char *test,const char *file,int line,const char *function){
 output=open("/rdxnu-assert.log",O_WRONLY|O_CREAT|O_TRUNC,0600);
 text(test);text("\n");text(file);text("\n");hex(line);text(function);text("\n");
 abort();
}
#include <time.h>
#include <errno.h>
int clock_gettime(clockid_t id,struct timespec *ts){
 static int (*real_clock)(clockid_t,struct timespec *);
 if(!real_clock)real_clock=dlsym(RTLD_NEXT,"clock_gettime");
 int result=real_clock(id,ts),saved=errno;
 if(result){output=open("/rdxnu-clock.log",O_WRONLY|O_CREAT|O_TRUNC,0600);hex(getpid());hex(id);hex(saved);hex(result);hex((uintptr_t)real_clock);
 for(unsigned i=0;i<32;i++)hex(((unsigned *)real_clock)[i]);
 Dl_info d={0};dladdr(real_clock,&d);
 uintptr_t global=*(uintptr_t *)((char *)d.dli_fbase+0x1bfe80);hex(global);hex(*(uintptr_t *)(global+0xe0));
 long retry=syscall(113,id,ts);hex(retry);hex(errno);}
 errno=saved;return result;
}
