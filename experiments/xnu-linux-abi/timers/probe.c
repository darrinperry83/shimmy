/* Identical raw ELF on Linux and XNU: realtime expiry and clock cancellation. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=0,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e))
#define CHECK(e) do{if(!(e)){static const char m[]="TIMER_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0);return 201;}}while(0)
#define SAY(s) do{static const char m[]=s;CHECK(S(64,1,m,sizeof(m)-1,0,0)==sizeof(m)-1);}while(0)
struct time {long sec,nsec;};struct timer {struct time interval,value;};
struct event {unsigned events,pad;U data;};
static struct time after(struct time t,long ns){t.nsec+=ns;if(t.nsec>=1000000000){t.sec++;t.nsec-=1000000000;}return t;}
static int interval_timer(void)
{
 U alarm=1UL<<13, old_mask=0;
 CHECK(S(135,0,&alarm,&old_mask,8,0)==0);
 long fd=S(74,-1,&alarm,8,0x80800,0), ep=S(20,0x80000,0,0,0,0);
 CHECK(fd>=0&&ep>=0);
 struct event watch={1,0,51},event;
 CHECK(S(21,ep,1,fd,&watch,0)==0);
 struct timer next={.interval={0,50000},.value={0,40000}}, previous={};
 CHECK(S(102,3,&previous,0,0,0)==-22);
 CHECK(S(103,0,&next,&previous,0,0)==0&&!previous.value.sec&&!previous.value.nsec);
 CHECK(S(102,0,&previous,0,0,0)==0&&previous.interval.nsec==50000);
 CHECK(S(22,ep,&event,1,2000,0)==1&&event.data==51);
 unsigned record[32];
 CHECK(S(63,fd,record,sizeof(record),0,0)==sizeof(record)&&record[0]==14);
 CHECK(S(103,0,0,&previous,0,0)==0&&previous.interval.nsec==50000);
 CHECK(S(102,0,&previous,0,0,0)==0&&!previous.value.sec&&!previous.value.nsec&&!previous.interval.nsec);
 next.value.nsec=1L<<32;
 CHECK(S(103,0,&next,0,0,0)==-22);
 next=(struct timer){.value={1,0}};
 CHECK(S(103,0,&next,(void *)1,0,0)==-14);
 CHECK(S(102,0,&previous,0,0,0)==0&&(previous.value.sec||previous.value.nsec));
 CHECK(S(103,0,0,0,0,0)==0);
 CHECK(S(57,fd,0,0,0,0)==0&&S(57,ep,0,0,0,0)==0);
 CHECK(S(135,2,&old_mask,0,8,0)==0);
 return 0;
}
int timer_main(void)
{
 CHECK(interval_timer()==0);
 CHECK(S(85,0,2,0,0,0)==-22);
 long fd=S(85,0,0x80800,0,0,0),ep=S(20,0x80000,0,0,0,0);CHECK(fd>=0&&ep>=0);
 struct event event={1,0,42},ready;CHECK(S(21,ep,1,fd,&event,0)==0);
 U count=0;CHECK(S(63,fd,&count,8,0,0)==-11);
 struct timer it={.value={0,30000000}},old={0};CHECK(S(86,fd,0,&it,&old,0)==0&&old.value.sec==0&&old.value.nsec==0);
 CHECK(S(22,ep,&ready,1,2000,0)==1&&ready.events==1&&ready.data==42);
 CHECK(S(63,fd,&count,8,0,0)==8&&count==1&&S(63,fd,&count,8,0,0)==-11);
 struct time now;CHECK(S(113,0,&now,0,0,0)==0);it.value=after(now,30000000);
 CHECK(S(86,fd,1,&it,0,0)==0&&S(22,ep,&ready,1,2000,0)==1);
 CHECK(S(63,fd,&count,8,0,0)==8&&count==1);
 long relative=S(85,0,0x80800,0,0,0),absolute=S(85,0,0x80800,0,0,0),other_ep=S(20,0x80000,0,0,0,0);CHECK(relative>=0&&absolute>=0&&other_ep>=0);
 struct event other_event={1,0,43};CHECK(S(21,other_ep,1,absolute,&other_event,0)==0);
 struct timer relative_it={.value={2,0}};CHECK(S(86,relative,0,&relative_it,0,0)==0);
 CHECK(S(113,0,&now,0,0,0)==0);struct timer absolute_it={.value=after(now,600000000)};CHECK(S(86,absolute,1,&absolute_it,0,0)==0);
 it.value=(struct time){0x7fffffffffffffffL,0};CHECK(S(86,fd,3,&it,0,0)==0);
 struct timer left;CHECK(S(87,fd,&left,0,0,0)==0&&left.value.sec>31536000);
 SAY("REALTIME_CANCEL_WAIT\n");
 CHECK(S(22,ep,&ready,1,5000,0)==1&&ready.events==1&&ready.data==42);
 CHECK(S(63,fd,&count,8,0,0)==-125&&S(63,fd,&count,8,0,0)==-11);
 CHECK(S(22,ep,&ready,1,0,0)==0);
 CHECK(S(22,other_ep,&ready,1,1000,0)==1&&ready.data==43&&S(63,absolute,&count,8,0,0)==8&&count==1);
 CHECK(S(63,relative,&count,8,0,0)==-11);
 int nonblock=0;CHECK(S(29,fd,0x5421,&nonblock,0,0)==0);
 CHECK(S(86,fd,3,&it,0,0)==0);SAY("REALTIME_CANCEL_AGAIN_WAIT\n");
 CHECK(S(63,fd,&count,8,0,0)==-125);nonblock=1;CHECK(S(29,fd,0x5421,&nonblock,0,0)==0);
 CHECK(S(63,relative,&count,8,0,0)==-11);
 CHECK(S(21,other_ep,2,absolute,0,0)==0);other_event.data=44;CHECK(S(21,other_ep,1,relative,&other_event,0)==0);
 CHECK(S(22,other_ep,&ready,1,3000,0)==1&&ready.data==44&&S(63,relative,&count,8,0,0)==8&&count==1);
 CHECK(S(21,other_ep,2,relative,0,0)==0&&S(57,other_ep,0,0,0,0)==0&&S(57,relative,0,0,0,0)==0&&S(57,absolute,0,0,0,0)==0);
 it=(struct timer){0};CHECK(S(86,fd,0,&it,0,0)==0&&S(63,fd,&count,8,0,0)==-11);
 CHECK(S(21,ep,2,fd,0,0)==0&&S(57,fd,0,0,0,0)==0&&S(57,ep,0,0,0,0)==0);
 SAY("LINUX_REALTIME_TIMERFD_PASS\n");return 0;
}
__asm__(".text\n.global _start\n_start:\nbl timer_main\nmov x8,#94\nsvc #0\nb .\n");
