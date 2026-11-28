/* Extend the shared raw mount fixture with ET edges retained across maxevents,
 * including an outer epoll watching an inner queue with pending deliveries. */
#define _start rd_mount_reference_entry
#include "probe.c"
#undef _start
static int outer=-1;
static int edge_wait(int queue,int expected,U token,unsigned bits){struct event e={0};long n=S(22,queue,&e,1,expected?500:0,0,0);if(n!=expected)trace_value(n);CHECK(n==expected);if(expected)CHECK(e.data==token&&(e.events&bits)==bits);return 0;}
static int drain_pair(unsigned bits){
 CHECK(edge_wait(outer,1,99,1)==0);struct event a={0},b={0};
 CHECK(S(22,ep,&a,1,500,0,0)==1&&(a.events&bits)==bits&&(a.data==41||a.data==42));
 CHECK(edge_wait(outer,1,99,1)==0);
 CHECK(S(22,ep,&b,1,500,0,0)==1&&(b.events&bits)==bits&&(b.data==41||b.data==42)&&b.data!=a.data);
 CHECK(edge_wait(ep,0,0,0)==0&&edge_wait(outer,0,0,0)==0);return 0;
}
static int edge_probe(void){
 CHECK(S(34,-100,"/tmp",0755,0,0,0)==0&&S(34,-100,"/tmp/childmnt",0755,0,0,0)==0);
 CHECK(S(40,"proc","/proc","proc",0,0,0)==0);
 held=(int)S(56,-100,"/proc/self/mountinfo",0x80000,0,0,0);independent=(int)S(56,-100,"/proc/self/mountinfo",0x80000,0,0,0);CHECK(held>=0&&independent>=0);
 ep=(int)S(20,0x80000,0,0,0,0,0);outer=(int)S(20,0x80000,0,0,0,0,0);CHECK(ep>=0&&outer>=0);
 struct event a={0x80000001U,0,41},b={0x80000001U,0,42},top={1,0,99};
 CHECK(S(21,ep,1,held,&a,0,0)==0&&S(21,ep,1,independent,&b,0,0)==0&&S(21,outer,1,ep,&top,0,0)==0);
 CHECK(drain_pair(1)==0);
 CHECK(make_mount()==0&&drain_pair(1)==0&&visible()==1);
 CHECK(S(40,0,"/tmp/childmnt",0,32|1|2|4,0,0)==0&&drain_pair(1)==0);
 CHECK(S(39,"/tmp/childmnt",0,0,0,0,0)==0&&drain_pair(1)==0&&visible()==0);return 0;
}
void _start(void){int r=edge_probe();if(outer>=0)S(57,outer,0,0,0,0,0);if(ep>=0)S(57,ep,0,0,0,0,0);if(held>=0)S(57,held,0,0,0,0,0);if(independent>=0)S(57,independent,0,0,0,0,0);S(39,"/tmp/childmnt",0,0,0,0,0);S(39,"/proc",0,0,0,0,0);S(35,-100,"/tmp/childmnt",0x200,0,0,0);S(35,-100,"/tmp",0x200,0,0,0);if(!r){static const char m[]="LINUX_MOUNT_EDGE_NESTED_PASS\n";S(64,1,m,sizeof(m)-1,0,0,0);}S(94,r,0,0,0,0,0);for(;;){}}
