#include <stdio.h>
#include <stdint.h>
static long clock_call(unsigned long scratch){
 struct {long sec,nsec;} t={0};
 register long x0 __asm__("x0")=1;
 register void *x1 __asm__("x1")=&t;
 register long x3 __asm__("x3")=0;
 register long x8 __asm__("x8")=113;
 register unsigned long x16 __asm__("x16")=scratch;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x3),"r"(x8),"r"(x16):"memory","cc");
 return x0;
}
int main(void){
 unsigned long values[]={0,0x80000000UL,0xffffffff80000000UL,~0UL};
 int failed=0;
 for(unsigned i=0;i<sizeof(values)/sizeof(values[0]);i++){
  long result=clock_call(values[i]);printf("x16=%lx result=%ld\n",values[i],result);if(result)failed=1;
 }
 if(!failed)puts("LINUX_ENTRY_SCRATCH_REGISTER_PASS");
 return failed;
}
