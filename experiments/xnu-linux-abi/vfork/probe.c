#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <signal.h>
#include <sys/resource.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern long rd_clone_vfork(unsigned long,void *,void (*)(void *),void *,unsigned long);
#define SIZE 65536UL
#define HALF (SIZE/2)
#define MAGIC 0x7264786eUL
struct shared {
 volatile unsigned long marker;
 volatile uintptr_t new_mapping;
 volatile long child_error;
 uintptr_t old_break;
 volatile uintptr_t new_break;
 void *mapping;
 const char *program;
 int mode;
 int pipefd[2];
 char fdtext[24];
};
static uint64_t now(void){struct timespec t;if(syscall(SYS_clock_gettime,1,&t))return 0;return (uint64_t)t.tv_sec*1000000000ULL+t.tv_nsec;}
static void delay(uint64_t ns){uint64_t end=now()+ns;while(now()<end){} }
static void caught_usr1(int signal){(void)signal;}
static __attribute__((noreturn)) void child(void *arg){
 struct shared *s=arg;
 if(s->mode==0){
  struct sigaction ignored={.sa_handler=SIG_IGN};
  sigset_t change;sigemptyset(&change);sigaddset(&change,SIGUSR2);
  if(sigaction(SIGUSR1,&ignored,NULL)||sigprocmask(SIG_UNBLOCK,&change,NULL))s->child_error=4;
  *(volatile unsigned long *)s->mapping=MAGIC;
  s->new_break=(uintptr_t)syscall(SYS_brk,s->old_break+SIZE);
  if(s->new_break!=s->old_break+SIZE)s->child_error=3;
  long p=syscall(SYS_mmap,0,HALF,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  if(p==-1)s->child_error=2;
  else{*(volatile unsigned long *)(uintptr_t)p=MAGIC+1;s->new_mapping=(uintptr_t)p;}
  if(syscall(SYS_munmap,(char *)s->mapping+HALF,HALF))s->child_error=1;
  delay(50000000ULL);s->marker=MAGIC;
  syscall(SYS_exit,37);
 }else if(s->mode==1){
  s->marker=MAGIC;
  char *args[]={(char *)s->program,"exec-child",s->fdtext,NULL};char *env[]={NULL};
  syscall(SYS_execve,s->program,args,env);
  s->child_error=errno;syscall(SYS_exit,126);
 }else if(s->mode==2){
  char *args[]={"/rdxnu-no-such-vfork-program",NULL};char *env[]={NULL};
  syscall(SYS_execve,args[0],args,env);
  s->child_error=errno;s->marker=MAGIC;syscall(SYS_exit,127);
 }else{
  s->marker=MAGIC;long pid=syscall(SYS_getpid);
  syscall(SYS_tgkill,pid,pid,9);syscall(SYS_exit,125);
 }
 __builtin_trap();
}
static int check(const char *program,int mode){
 void *stack=mmap(NULL,SIZE*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
 void *mapping=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
 if(stack==MAP_FAILED||mapping==MAP_FAILED)return 10;
 struct shared s={.mapping=mapping,.program=program,.mode=mode,.pipefd={-1,-1}};
 if(mode==1){if(pipe(s.pipefd))return 24;snprintf(s.fdtext,sizeof(s.fdtext),"%d",s.pipefd[0]);}
 struct sigaction saved_action={0};sigset_t saved_mask;
 if(mode==0){
  struct sigaction action={.sa_handler=caught_usr1};sigemptyset(&action.sa_mask);
  sigset_t change;sigemptyset(&change);sigaddset(&change,SIGUSR2);
  if(sigaction(SIGUSR1,&action,&saved_action)||sigprocmask(SIG_BLOCK,&change,&saved_mask))return 40;
 }
 if(mode==0)s.old_break=(uintptr_t)syscall(SYS_brk,0);
 /* Like musl posix_spawn, the exec case leaves a nonzero value in the unused TLS slot. */
 uint64_t begin=now();long pid=rd_clone_vfork(0x4111,(char *)stack+SIZE*2,child,&s,mode==1?MAGIC:0);uint64_t elapsed=now()-begin;
 if(pid<=0){printf("VFORK_CLONE_ERROR mode=%d raw=%ld\n",mode,pid);return 11;}
 int status=0,failed=0;
 if(s.marker!=MAGIC)failed=12;
 if(mode==0){
  struct sigaction observed={0};sigset_t observed_mask;
  if(sigaction(SIGUSR1,NULL,&observed)||observed.sa_handler!=caught_usr1)failed=41;
  if(sigprocmask(SIG_SETMASK,NULL,&observed_mask)||sigismember(&observed_mask,SIGUSR2)!=1)failed=42;
  if(sigaction(SIGUSR1,&saved_action,NULL)||sigprocmask(SIG_SETMASK,&saved_mask,NULL))failed=43;
  if((uintptr_t)syscall(SYS_brk,0)!=s.old_break+SIZE)failed=27;
  if((uintptr_t)syscall(SYS_brk,s.old_break)!=s.old_break)failed=28;
  if(elapsed<50000000ULL||s.child_error||!s.new_mapping||*(volatile unsigned long *)mapping!=MAGIC)failed=13;
  if(!failed&&*(volatile unsigned long *)s.new_mapping!=MAGIC+1)failed=14;
  errno=0;
  if(mprotect((char *)mapping+HALF,HALF,PROT_READ|PROT_WRITE)!=-1||errno!=ENOMEM)failed=15;
 }else if(mode==1){
  if(s.child_error)failed=16;
  if(waitpid((pid_t)pid,&status,WNOHANG)!=0)failed=17;
  char token=42;if(write(s.pipefd[1],&token,1)!=1)failed=25;
 }else if(mode==2&&s.child_error!=ENOENT)failed=18;
 if(waitpid((pid_t)pid,&status,0)!=pid)failed=19;
 if(mode==0&&(!WIFEXITED(status)||WEXITSTATUS(status)!=37))failed=20;
 if(mode==1&&(!WIFEXITED(status)||WEXITSTATUS(status)!=42))failed=21;
 if(mode==2&&(!WIFEXITED(status)||WEXITSTATUS(status)!=127))failed=22;
 if(mode==3&&(!WIFSIGNALED(status)||WTERMSIG(status)!=9))failed=23;
 if(mode==1){close(s.pipefd[0]);close(s.pipefd[1]);}
 if(s.new_mapping)munmap((void *)s.new_mapping,HALF);
 munmap(mapping,SIZE);munmap(stack,SIZE*2);
 printf("VFORK_CASE mode=%d status=%d elapsed_ns=%llu error=%d\n",mode,status,(unsigned long long)elapsed,failed);
 return failed;
}
static int cow_control(unsigned long unused_tls){
 volatile unsigned long *mapping=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
 if(mapping==MAP_FAILED)return 30;
 uintptr_t initial=(uintptr_t)syscall(SYS_brk,0);
 long pid=syscall(SYS_clone,17,0,0,unused_tls,0);
 if(pid<0){printf("FORK_CLONE_ERROR errno=%d unused_tls=%d\n",errno,unused_tls!=0);return 31;}
 if(!pid){
  if((uintptr_t)syscall(SYS_brk,0)!=initial)syscall(SYS_exit,32);
  if((uintptr_t)syscall(SYS_brk,initial+SIZE)!=initial+SIZE)syscall(SYS_exit,33);
  *mapping=MAGIC;syscall(SYS_exit,37);__builtin_trap();
 }
 int status=0;if(waitpid((pid_t)pid,&status,0)!=pid||!WIFEXITED(status)||WEXITSTATUS(status)!=37)return 34;
 if(*mapping||(uintptr_t)syscall(SYS_brk,0)!=initial)return 35;
 if((uintptr_t)syscall(SYS_brk,initial+SIZE)!=initial+SIZE)return 36;
 if((uintptr_t)syscall(SYS_brk,initial)!=initial)return 38;
 munmap((void *)mapping,SIZE);puts("LINUX_MM_COW_BOOKKEEPING_PASS");return 0;
}
static int creation_rollback(void){
 if(geteuid()==0)return 0;
 struct rlimit before;if(getrlimit(RLIMIT_NPROC,&before))return 44;
 struct rlimit limited=before;limited.rlim_cur=0;if(setrlimit(RLIMIT_NPROC,&limited))return 45;
 void *stack=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
 if(stack==MAP_FAILED)return 46;
 struct shared s={.mode=3};long result=rd_clone_vfork(0x4111,(char *)stack+SIZE,child,&s,0);
 int error=setrlimit(RLIMIT_NPROC,&before);munmap(stack,SIZE);
 printf("VFORK_CREATION_ROLLBACK result=%ld restore_error=%d marker=%lu\n",result,error,s.marker);
 if(result!=-EAGAIN||error||s.marker)return 47;
 puts("LINUX_VFORK_CREATION_ROLLBACK_PASS");return 0;
}
int main(int argc,char **argv){
 if(argc==3&&!strcmp(argv[1],"exec-child")){
  char token=0;if(read(atoi(argv[2]),&token,1)!=1||token!=42)return 26;
  return 42;
 }
 int control=cow_control(0);if(control)return control;
 if(argc==2&&!strcmp(argv[1],"fork-unused-tls"))return cow_control(MAGIC);
 if(argc==2&&!strcmp(argv[1],"mm-only"))return 0;
 for(int repeat=0;repeat<3;repeat++)
  for(int mode=0;mode<4;mode++){int error=check(argv[0],mode);if(error)return error;}
 control=cow_control(MAGIC);if(control)return control;
 int rollback=creation_rollback();if(rollback)return rollback;
 puts("LINUX_VFORK_SHARED_VM_PASS");return 0;
}
