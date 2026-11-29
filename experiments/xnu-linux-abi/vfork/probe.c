#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <signal.h>
#include <pthread.h>
#include <poll.h>
#include <spawn.h>
#include <stdatomic.h>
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
extern char **environ;
struct concurrent_child {
 _Atomic unsigned *ready;
 void *stack;
 int error;
};
struct orphan_child {
 void *stack;
 int go,report;
 volatile unsigned marker;
};
static void orphan_child(void *arg){
 struct orphan_child *lane=arg;
 char token='r';
 lane->marker=MAGIC;
 if(write(lane->report,&token,1)!=1||read(lane->go,&token,1)!=1||lane->marker!=MAGIC)
  syscall(SYS_exit,58);
 token='d';
 if(write(lane->report,&token,1)!=1)syscall(SYS_exit,59);
 syscall(SYS_exit,0);
}
static void *orphan_spawn(void *arg){
 struct orphan_child *lane=arg;
 long pid=rd_clone_vfork(0x4111,(char *)lane->stack+SIZE,orphan_child,lane,0);
 /* Both threads should remain in clone until they are terminated. */
 if(pid<0)_exit(60);
 return NULL;
}
static int read_token(int fd,char expected){
 struct pollfd poll_fd={.fd=fd,.events=POLLIN};
 char token;
 return poll(&poll_fd,1,3000)==1&&read(fd,&token,1)==1&&token==expected;
}
static int owner_death(void){
 int report[2],go[2][2];
 if(pipe(report)||pipe(go[0])||pipe(go[1]))return 61;
 pid_t owner=fork();
 if(owner<0)return 62;
 if(owner==0){
  close(report[0]);
  struct orphan_child lanes[2]={{.go=go[0][0],.report=report[1]},{.go=go[1][0],.report=report[1]}};
  for(unsigned i=0;i<2;i++){
   close(go[i][1]);
   lanes[i].stack=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
   if(lanes[i].stack==MAP_FAILED)_exit(63);
  }
  pthread_t thread;
  if(pthread_create(&thread,NULL,orphan_spawn,&lanes[0]))_exit(64);
  orphan_spawn(&lanes[1]);
  _exit(65);
 }
 close(report[1]);close(go[0][0]);close(go[1][0]);
 int ready=read_token(report[0],'r')&&read_token(report[0],'r');
 int sent=kill(owner,SIGKILL);
 int status=0;pid_t exited;
 uint64_t deadline=now()+2000000000ULL;
 while((exited=waitpid(owner,&status,WNOHANG))==0&&now()<deadline)
  usleep(1000);
 int done[2]={0,0};
 if(ready){
  char token='g';
  for(unsigned i=0;i<2;i++)
   done[i]=write(go[i][1],&token,1)==1&&read_token(report[0],'d');
 }
 close(go[0][1]);close(go[1][1]);close(report[0]);
 if(!exited)waitpid(owner,&status,0);
 printf("VFORK_OWNER_DEATH ready=%d owners_reaped=%d borrowers_finished=%d,%d\n",
  ready,exited==owner,done[0],done[1]);
 if(!ready||sent||exited!=owner||!WIFSIGNALED(status)||WTERMSIG(status)!=SIGKILL||!done[0]||!done[1])return 66;
 puts("LINUX_VFORK_OWNER_DEATH_PASS");return 0;
}
/* Both children must run while their own callers are parked in clone and
 * while the other child still holds the very same map. */
static void concurrent_child(void *arg){
 struct concurrent_child *lane=arg;
 atomic_fetch_add(lane->ready,1);
 uint64_t deadline=now()+2000000000ULL;
 while(atomic_load(lane->ready)!=2&&now()<deadline){}
 syscall(SYS_exit,atomic_load(lane->ready)==2?37:49);
}
static int check_spawn(const char *program){
 pid_t child_pid;
 char *args[]={(char *)program,"spawn-child",NULL};
 int error=posix_spawn(&child_pid,program,NULL,NULL,args,environ);
 if(error)return error;
 int status;
 if(waitpid(child_pid,&status,0)!=child_pid)return errno;
 if(!WIFEXITED(status)||WEXITSTATUS(status)!=41)return EIO;
 error=posix_spawn(&child_pid,"/rdxnu-no-such-vfork-program",NULL,NULL,args,environ);
 return error==ENOENT?0:EIO;
}
static void *concurrent_spawn(void *arg){
 struct concurrent_child *lane=arg;
 long pid=rd_clone_vfork(0x4111,(char *)lane->stack+SIZE,concurrent_child,lane,0);
 int status=0;
 if(pid<0)lane->error=(int)-pid;
 else if(waitpid(pid,&status,0)!=pid||!WIFEXITED(status)||WEXITSTATUS(status)!=37)lane->error=EIO;
 return NULL;
}
static void *spawn_sibling(void *arg){
 int fd=*(int *)arg;
 char token;
 return read(fd,&token,1)==1&&token=='s'?NULL:arg;
}
static int concurrent(const char *program){
 _Atomic unsigned ready=0;
 struct concurrent_child lanes[2]={{.ready=&ready},{.ready=&ready}};
 for(unsigned i=0;i<2;i++){
  lanes[i].stack=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  if(lanes[i].stack==MAP_FAILED)return 50;
 }
 pthread_t thread;
 if(pthread_create(&thread,NULL,concurrent_spawn,&lanes[0]))return 51;
 concurrent_spawn(&lanes[1]);
 if(pthread_join(thread,NULL))return 52;
 printf("VFORK_CONCURRENT errors=%d,%d shared=%u\n",lanes[0].error,lanes[1].error,atomic_load(&ready));
 for(unsigned i=0;i<2;i++)munmap(lanes[i].stack,SIZE);
 if(lanes[0].error||lanes[1].error||atomic_load(&ready)!=2)return 53;
 /* Keep a live sibling through both the exec success and the errno path. */
 int hold[2];
 if(pipe(hold))return 54;
 if(pthread_create(&thread,NULL,spawn_sibling,&hold[0]))return 55;
 int error=check_spawn(program);
 char token='s';void *sibling_result;
 if(write(hold[1],&token,1)!=1||pthread_join(thread,&sibling_result)||sibling_result)return 56;
 close(hold[0]);close(hold[1]);
 printf("VFORK_THREADED_POSIX_SPAWN error=%d\n",error);
 if(error)return 57;
 puts("LINUX_VFORK_MULTITHREADED_PASS");return 0;
}
int main(int argc,char **argv){
 setvbuf(stdout,NULL,_IONBF,0);
 if(argc==2&&!strcmp(argv[1],"spawn-child"))return 41;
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
 int threaded=concurrent(argv[0]);if(threaded)return threaded;
 int death=owner_death();if(death)return death;
 puts("LINUX_VFORK_SHARED_VM_PASS");return 0;
}
