/* Exercise native process-exit cleanup, including sockets never accepted.
 * Successful I/O followed by explicit close does not cover these paths. */
#define _start rd_stream_normal_entry
#include "stream_probe.c"
#undef _start
static void connect_failure(unsigned mode,long result)
{
 char text[]="TEARDOWN_CONNECT mode=0 result=0x0000000000000000\n";
 text[22]=(char)('0'+mode);
 for(unsigned i=0;i<16;i++)text[33+i]="0123456789abcdef"[((U)result>>(60-4*i))&15];
 S(64,2,text,sizeof(text)-1,0,0,0);
}
static int teardown_case(unsigned mode)
{
 if(!mode){int pair[2];CHECK(S(199,1,1,0,pair,0,0)==0);return 0;}
 if(mode>=4&&mode<=6){
  int pair[2];CHECK(S(199,1,1,0,pair,0,0)==0);
  if(mode==4){CHECK(closefd(pair[0]));return 0;}
  char byte='R';struct iov iov={&byte,1};struct rights rights={20,1,1,-1,0};struct msg msg={0,0,0,&iov,1,&rights,sizeof(rights),0,0};
  if(mode==5){CHECK(S(211,pair[0],&msg,0x4000,0,0,0)==-9);return 0;}
  long file=S(56,-100,"/probe",0,0,0,0);CHECK(file>=0);rights.fd=(int)file;
  CHECK(S(211,pair[0],&msg,0x4000,0,0,0)==1&&closefd((int)file));msg.control=(void *)1;
  CHECK(S(212,pair[1],&msg,0x40000000,0,0,0)==1&&(msg.flags&8));return 0;
 }
 struct addr address={1,"/end0"};address.path[4]=(char)('0'+mode);
 long listener=S(198,1,1,0,0,0,0);CHECK(listener>=0&&S(200,listener,&address,8,0,0,0)==0&&S(201,listener,8,0,0,0,0)==0);
 if(mode>=2){long client=S(198,1,1,0,0,0,0);CHECK(client>=0);long connected=S(203,client,&address,8,0,0,0);if(connected)connect_failure(mode,connected);CHECK(connected==0);}
 if(mode==3)CHECK(S(242,listener,0,0,0,0,0)>=0);
 if(mode==7){unsigned size=sizeof(address);CHECK(S(242,listener,(void *)1,&size,0,0,0)==-14);}
 /* Leave every descriptor open for the actual native process-exit path. */
 return 0;
}
static int teardown(void)
{
 for(unsigned round=0;round<20;round++)for(unsigned mode=0;mode<8;mode++){
  long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){int result=teardown_case(mode);S(94,result,0,0,0,0,0);return 205;}
  int status=-1;CHECK(S(260,child,&status,0,0,0,0)==child&&status==0);
  if((mode>=1&&mode<=3)||mode==7){char path[]="/end0";path[4]=(char)('0'+mode);CHECK(S(35,-100,path,0,0,0,0)==0);}
 }
 /* Domain-owner exit must also close live native stream fileglobs. */
 CHECK(teardown_case(0)==0);return 0;
}
void _start(void)
{
 int result=teardown();
 if(!result){static const char pass[]="LINUX_SERVICE_STREAM_IPC_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);}
 S(94,result,0,0,0,0,0);for(;;){}
}
