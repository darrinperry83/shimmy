#define _GNU_SOURCE
#include <signal.h>
#include <ucontext.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
static volatile unsigned long requested;
extern void pstate_landing(void);
/* BTI jc accepts every legal BTYPE. Read flags before a flag-setting
 * instruction, then exit directly instead of relying on raise's stack frame. */
__asm__(".text\n.balign 4\n.global pstate_landing\n.type pstate_landing,%function\npstate_landing:\n"
 "hint #38\nmrs x2,nzcv\ncmp x2,x19\nb.ne 1f\n"
 "mrs x3,S3_3_C4_C2_5\nlsr x3,x3,#24\nand x3,x3,#1\ncmp x3,x20\nb.ne 1f\n"
 "mov x0,#0\nb 2f\n1: mov x0,#41\n2: mov x8,#94\nsvc #0\nb .\n");
static void handler(int signal,siginfo_t *info,void *raw){
 (void)signal;(void)info;ucontext_t *u=raw;
 const unsigned long mask=0xf1001c00UL;
 u->uc_mcontext.pstate=(u->uc_mcontext.pstate&~mask)|requested;
 u->uc_mcontext.pc=(uintptr_t)pstate_landing;
 u->uc_mcontext.regs[19]=requested&0xf0000000UL;
 u->uc_mcontext.regs[20]=(requested>>24)&1;
}
int main(void){
 struct rlimit core={0,0};if(setrlimit(RLIMIT_CORE,&core))return 4;
 const unsigned long cases[]={0,0xf0000000UL,0x1000UL,0x1000000UL,0x400UL,0x800UL,0xc00UL,0xf1001c00UL,0x80UL,4UL};int failed=0;
 for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++){
  pid_t p=fork();if(p<0)return 2;
  if(!p){requested=cases[i];struct sigaction a={.sa_sigaction=handler,.sa_flags=SA_SIGINFO};sigemptyset(&a.sa_mask);if(sigaction(SIGUSR1,&a,0)||raise(SIGUSR1))_exit(123);_exit(124);}
  int status;if(waitpid(p,&status,0)!=p)return 3;
  int expected=i>=8?WIFSIGNALED(status)&&WTERMSIG(status)==SIGSEGV:status==0;
  printf("SIGNAL_PSTATE mask=%lx status=%d expected=%d\n",cases[i],status,expected);if(!expected)failed=1;
 }
 if(!failed)puts("LINUX_SIGNAL_PSTATE_PASS");
 return failed;
}
