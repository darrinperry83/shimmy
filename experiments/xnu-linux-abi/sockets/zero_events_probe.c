/* Zero-interest subscriptions are real registrations: retain HUP/ERR without
 * reporting unread payload, then support MOD and RDHUP-only ONESHOT rearming. */
#define _start rd_prior_start
#include "stream_probe.c"
#undef _start
static int zero_interest(void)
{
 int pair[2];CHECK(S(199,1,0x80001,0,pair,0,0)==0);
 long ep=S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);struct event event={0,0,41};
 CHECK(S(21,ep,1,pair[0],&event,0,0)==0&&S(22,ep,&event,1,0,0,0)==0);
 CHECK(S(64,pair[1],"Z",1,0,0,0)==1&&S(22,ep,&event,1,25,0,0)==0);
 CHECK(S(210,pair[1],1,0,0,0,0)==0&&S(22,ep,&event,1,25,0,0)==0);
 CHECK(closefd(pair[1]));
 for(unsigned i=0;i<3;i++)CHECK(S(22,ep,&event,1,1000,0,0)==1&&event.data==41&&(event.events&16)&&!(event.events&1));
 event.events=1;CHECK(S(21,ep,3,pair[0],&event,0,0)==0&&S(22,ep,&event,1,1000,0,0)==1&&(event.events&17)==17);
 char byte=0;CHECK(S(63,pair[0],&byte,1,0,0,0)==1&&byte=='Z'&&S(63,pair[0],&byte,1,0,0,0)==0);
 CHECK(closefd(pair[0])&&closefd((int)ep));return 0;
}
static int rdhup_oneshot(void)
{
 int pair[2];CHECK(S(199,1,0x80001,0,pair,0,0)==0);
 long ep=S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);struct event event={0x40002000U,0,42};
 CHECK(S(21,ep,1,pair[0],&event,0,0)==0&&S(64,pair[1],"H",1,0,0,0)==1&&S(22,ep,&event,1,25,0,0)==0);
 CHECK(S(210,pair[1],1,0,0,0,0)==0&&S(22,ep,&event,1,1000,0,0)==1&&event.data==42&&event.events==0x2000);
 CHECK(S(22,ep,&event,1,25,0,0)==0);event.events=0x40002000U;
 CHECK(S(21,ep,3,pair[0],&event,0,0)==0&&S(22,ep,&event,1,1000,0,0)==1&&event.events==0x2000);
 CHECK(S(22,ep,&event,1,25,0,0)==0);char byte=0;
 CHECK(S(63,pair[0],&byte,1,0,0,0)==1&&byte=='H'&&S(63,pair[0],&byte,1,0,0,0)==0);
 CHECK(closefd(pair[0])&&closefd(pair[1])&&closefd((int)ep));return 0;
}
static int edge_stream(void)
{
 int pair[2];CHECK(S(199,1,0x80801,0,pair,0,0)==0);
 long ep=S(20,0x80000,0,0,0,0,0);CHECK(ep>=0);
 struct event event={0x80002001U,0,43};
 CHECK(S(21,ep,1,pair[0],&event,0,0)==0);
 CHECK(S(64,pair[1],"A",1,0,0,0)==1&&S(22,ep,&event,1,1000,0,0)==1&&event.events==1&&event.data==43);
 CHECK(S(22,ep,&event,1,0,0,0)==0);
 char byte=0;CHECK(S(63,pair[0],&byte,1,0,0,0)==1&&byte=='A');
 CHECK(S(64,pair[1],"B",1,0,0,0)==1&&S(22,ep,&event,1,1000,0,0)==1&&event.events==1);
 CHECK(S(63,pair[0],&byte,1,0,0,0)==1&&byte=='B');
 CHECK(closefd(pair[1])&&S(22,ep,&event,1,1000,0,0)==1&&(event.events&0x2011)==0x2011);
 CHECK(S(22,ep,&event,1,0,0,0)==0&&closefd(pair[0])&&closefd((int)ep));
 return 0;
}
void _start(void)
{
 int result=transfer();if(!result)result=listening();if(!result)result=zero_interest();if(!result)result=rdhup_oneshot();
 if(!result)result=edge_stream();
 if(!result){static const char pass[]="LINUX_SERVICE_STREAM_IPC_PASS\nLINUX_SOCKET_ZERO_INTEREST_HUP_ONESHOT_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);}
 S(94,result,0,0,0,0,0);for(;;){}
}
