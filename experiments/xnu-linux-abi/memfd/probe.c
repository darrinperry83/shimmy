/* Anonymous serialization file byte-I/O, descriptor aliases and sealing. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e,U f)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=f,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e,f) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e),(U)(f))
#define CHECK(e) do{if(!(e)){static const char m[]="MEMFD_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0,0);return 201;}}while(0)
int memfd_main(void)
{
 long ordinary=S(56,-100,"/ordinary",2,0,0,0);CHECK(ordinary>=0);
 char direct[2]={0};CHECK(S(62,ordinary,4,0,0,0,0)==4&&S(68,ordinary,"ok",2,0,0,0)==2&&S(62,ordinary,0,1,0,0,0)==4);
 CHECK(S(67,ordinary,direct,2,0,0,0)==2&&direct[0]=='o'&&direct[1]=='k'&&S(62,ordinary,0,1,0,0,0)==4);
 CHECK(S(67,ordinary,(void *)1,1,0,0,0)==-14&&S(67,-1,direct,1,0,0,0)==-9);
 CHECK(S(67,ordinary,direct,1,-1,0,0)==-22&&S(68,ordinary,direct,1,-1,0,0)==-22&&S(57,ordinary,0,0,0,0,0)==0);
 ordinary=S(56,-100,"/ordinary",0x200000,0,0,0);CHECK(ordinary>=0);
 CHECK(S(67,ordinary,direct,1,0,0,0)==-9&&S(68,ordinary,direct,1,0,0,0)==-9&&S(57,ordinary,0,0,0,0,0)==0);
 int pipes[2];CHECK(S(59,pipes,0,0,0,0,0)==0);
 CHECK(S(67,pipes[0],direct,1,0,0,0)==-29&&S(68,pipes[1],direct,1,0,0,0)==-29);
 CHECK(S(57,pipes[0],0,0,0,0,0)==0&&S(57,pipes[1],0,0,0,0,0)==0);
 static const char io[]="LINUX_POSITIONED_IO_PASS\n";S(64,1,io,sizeof(io)-1,0,0,0);
 CHECK(S(279,"bad",0x80000000,0,0,0,0)==-22);
 CHECK(S(279,(void *)1,3,0,0,0,0)==-14);
 long fd=S(279,"serialize",3,0,0,0,0);CHECK(fd>=0);
 long fdflags=S(25,fd,1,0,0,0,0),status=S(25,fd,3,0,0,0,0);
 if(fdflags!=1||(status&~0x20000L)!=2){char text[]="MEMFD_FLAGS 00000000 00000000\n";for(int i=0;i<8;i++){unsigned a=((unsigned long)fdflags>>(28-4*i))&15,b=((unsigned long)status>>(28-4*i))&15;text[12+i]="0123456789abcdef"[a];text[21+i]="0123456789abcdef"[b];}S(64,2,text,sizeof(text)-1,0,0,0);}
 CHECK(fdflags==1&&(status&~0x20000L)==2);
 CHECK(S(25,fd,1034,0,0,0,0)==0);
#ifdef RD_MEMFD_CONSTRAINTS
 CHECK(S(222,0,16384,5,1,fd,0)==-95);
 CHECK(S(25,fd,4,0x402,0,0,0)==0);
 CHECK(S(68,fd,"x",1,0,0,0)==-95);
 CHECK(S(25,fd,4,2,0,0,0)==0);
 static const char limit[]="XNU_MEMFD_MAPPING_BOUNDARY_PASS\n";S(64,1,limit,sizeof(limit)-1,0,0,0);
#endif
 CHECK(S(64,fd,"hello",5,0,0,0)==5&&S(62,fd,0,0,0,0,0)==0);
 char b[8]={0};CHECK(S(63,fd,b,8,0,0,0)==5&&b[0]=='h'&&b[4]=='o');
 CHECK(S(46,fd,8,0,0,0,0)==0);
 CHECK(S(67,fd,b,3,5,0,0)==3);
 CHECK(b[0]==0&&b[2]==0&&S(62,fd,0,1,0,0,0)==5);
 long alias=S(23,fd,0,0,0,0,0);CHECK(alias>=0);
 CHECK(S(25,fd,1033,2,0,0,0)==0&&S(46,alias,7,0,0,0,0)==-1);
 CHECK(S(46,alias,8,0,0,0,0)==0&&S(46,alias,9,0,0,0,0)==0);
 long child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){long r=S(25,alias,1033,4,0,0,0);S(94,r?202:0,0,0,0,0,0);return 203;}
 int child_status=-1;CHECK(S(260,child,&child_status,0,0,0,0)==child&&child_status==0);
 CHECK(S(25,fd,1034,0,0,0,0)==6&&S(46,fd,10,0,0,0,0)==-1);
 CHECK(S(68,fd,"!",1,9,0,0)==-1&&S(68,alias,"!",1,0,0,0)==1&&S(62,fd,0,1,0,0,0)==5);
 CHECK(S(25,fd,1033,8,0,0,0)==0&&S(64,alias,"!",1,0,0,0)==-1&&S(68,alias,"!",1,0,0,0)==-1);
 CHECK(S(25,alias,1034,0,0,0,0)==14&&S(25,fd,1033,1,0,0,0)==0);
 CHECK(S(25,fd,1034,0,0,0,0)==15&&S(25,fd,1033,0,0,0,0)==-1);
 CHECK(S(25,fd,1033,0x80000000,0,0,0)==-22);
 CHECK(S(57,fd,0,0,0,0,0)==0&&S(67,alias,b,1,0,0,0)==1&&b[0]=='!');
 CHECK(S(57,alias,0,0,0,0,0)==0&&S(25,alias,1034,0,0,0,0)==-9);
 fd=S(279,"locked",0,0,0,0,0);CHECK(fd>=0&&S(25,fd,1,0,0,0,0)==0);
 CHECK(S(25,fd,1034,0,0,0,0)==1&&S(25,fd,1033,8,0,0,0)==-1);
 CHECK(S(64,fd,"ok",2,0,0,0)==2&&S(57,fd,0,0,0,0,0)==0);
 fd=S(279,"future",2,0,0,0,0);CHECK(fd>=0);
 CHECK(S(64,fd,"ok",2,0,0,0)==2&&S(25,fd,1033,16,0,0,0)==0&&S(25,fd,1034,0,0,0,0)==16);
 CHECK(S(64,fd,"!",1,0,0,0)==-1&&S(46,fd,4,0,0,0,0)==0&&S(57,fd,0,0,0,0,0)==0);
 fd=S(279,"shared",3,0,0,0,0);CHECK(fd>=0&&S(46,fd,16384,0,0,0,0)==0);
 long mapping=S(222,0,16384,3,1,fd,0);CHECK(mapping>0);
 volatile char *shared=(volatile char *)mapping;
 *shared='A';
 CHECK(S(67,fd,b,1,0,0,0)==1&&b[0]=='A');
 child=S(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){*shared='B';S(94,0,0,0,0,0,0);return 203;}
 CHECK(S(260,child,&child_status,0,0,0,0)==child&&child_status==0&&*shared=='B');
 CHECK(S(25,fd,1033,8,0,0,0)==-16&&S(25,fd,1034,0,0,0,0)==0);
 CHECK(S(25,fd,1033,16,0,0,0)==0);
 *shared='C';
 CHECK(S(67,fd,b,1,0,0,0)==1&&b[0]=='C');
 CHECK(S(222,0,16384,3,1,fd,0)==-1);
 CHECK(S(215,mapping,16384,0,0,0,0)==0);
 CHECK(S(25,fd,1033,8,0,0,0)==0);
 long readonly=S(222,0,16384,1,1,fd,0);
 CHECK(readonly>0&&*(volatile char *)readonly=='C');
 CHECK(S(226,readonly,16384,3,0,0,0)==-13);
 CHECK(S(215,readonly,16384,0,0,0,0)==0);
 long private=S(222,0,16384,3,2,fd,0);CHECK(private>0);
 *(volatile char *)private='D';
 CHECK(S(67,fd,b,1,0,0,0)==1&&b[0]=='C');
 CHECK(S(215,private,16384,0,0,0,0)==0&&S(57,fd,0,0,0,0,0)==0);
 static const char pass[]="LINUX_MEMFD_SERIALIZATION_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nbl memfd_main\nmov x8,#94\nsvc #0\nb .\n");
