/* Native-only domain boundary test. This refusal is deliberately unsupported
 * interoperability, not Linux behavior or a Linux reference comparison. */
#define _start rd_stream_normal_entry
#include "stream_probe.c"
#undef _start
static int rejected(void)
{
 struct addr address={1,"/foreign"};
 for(unsigned i=0;i<32;i++){
  long client=S(198,1,1,0,0,0,0);CHECK(client>=0);
  long connected=S(203,client,&address,11,0,0,0);
  if(connected!=-13){
   char text[]="FOREIGN_CONNECT result=0x0000000000000000\n";
   for(unsigned n=0;n<16;n++)text[25+n]="0123456789abcdef"[((U)connected>>(60-4*n))&15];
   S(64,2,text,sizeof(text)-1,0,0,0);
  }
  CHECK(connected==-13);
  CHECK(closefd((int)client));
 }
 return 0;
}
void _start(void)
{
 int result=rejected();
 if(!result){static const char pass[]="XNU_FOREIGN_STREAM_REFUSAL_PASS\n";S(64,1,pass,sizeof(pass)-1,0,0,0);}
 S(94,result,0,0,0,0,0);for(;;){}
}
