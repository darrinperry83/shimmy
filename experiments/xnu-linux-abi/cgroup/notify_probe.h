/* Shared Linux/native control-group notification contract. */
struct cg_inotify_event {int wd;unsigned mask,cookie,length;};
struct cg_notify_ready {unsigned events,pad;U data;};
static long cg_notify_fd,cg_notify_alias,cg_notify_ep,cg_notify_wd;
static int notify_start(void)
{
 const char *path="/cg/rdxnu-test/cgroup.events";
 CHECK(S(26,2,0,0,0,0)==-22);
 cg_notify_fd=S(26,0x80800,0,0,0,0);CHECK(cg_notify_fd>=0);
 CHECK(S(25,cg_notify_fd,3,0,0,0)==0x800&&S(25,cg_notify_fd,1,0,0,0)==1);
 CHECK(S(27,-1,path,2,0,0)==-9&&S(27,cg_notify_fd,path,0,0,0)==-22);
 CHECK(S(27,cg_notify_fd,path,0x1000002,0,0)==-20);
 cg_notify_wd=S(27,cg_notify_fd,path,2,0,0);CHECK(cg_notify_wd>0&&S(27,cg_notify_fd,path,2,0,0)==cg_notify_wd);
 cg_notify_alias=S(25,cg_notify_fd,0,32,0,0);CHECK(cg_notify_alias>=32);
 cg_notify_ep=S(20,0x80000,0,0,0,0);struct cg_notify_ready event={1,0,0x123456};
 CHECK(cg_notify_ep>=0&&S(21,cg_notify_ep,1,cg_notify_fd,&event,0)==0);
 struct cg_inotify_event got;CHECK(S(63,cg_notify_alias,&got,sizeof(got),0,0)==-11);return 0;
}
static int notify_event(unsigned mask)
{
 struct cg_notify_ready ready;struct cg_inotify_event event;int bytes=-1;
 CHECK(S(22,cg_notify_ep,&ready,1,2000,0)==1&&ready.events==1&&ready.data==0x123456);
 CHECK(S(29,cg_notify_alias,0x541b,&bytes,0,0)==0&&bytes==16);
 CHECK(S(63,cg_notify_alias,&event,15,0,0)==-22);
 CHECK(S(63,cg_notify_alias,&event,sizeof(event),0,0)==sizeof(event)&&event.wd==cg_notify_wd&&event.mask==mask&&event.cookie==0&&event.length==0);
 CHECK(S(63,cg_notify_alias,&event,sizeof(event),0,0)==-11);return 0;
}
static int notify_none(void)
{struct cg_notify_ready ready;CHECK(S(22,cg_notify_ep,&ready,1,0,0)==0);return 0;}
static int notify_child_lifecycle(void)
{
 int release[2];CHECK(S(59,release,0,0,0,0)==0);
 long child=S(220,17,0,0,0,0);CHECK(child>=0);
 if(!child){
  CHECK(S(57,release[1],0,0,0,0)==0);struct {long sec,nsec;} delay={0,100000000};CHECK(S(73,0,0,&delay,0,0)==0);
  CHECK(writefile("/cg/rdxnu-test/cgroup.procs","0\n")==2);char byte=0;
  CHECK(S(63,release[0],&byte,1,0,0)==1&&byte=='R');S(94,0,0,0,0,0);for(;;){}
 }
 CHECK(S(57,release[0],0,0,0,0)==0&&notify_event(2)==0);
 char text[128];CHECK(readfile("/cg/rdxnu-test/cgroup.events",text,sizeof(text))>0&&contains(text,"populated 1\n"));
 CHECK(S(64,release[1],"R",1,0,0)==1&&S(57,release[1],0,0,0,0)==0);
 CHECK(notify_event(2)==0);int status=-1;CHECK(S(260,child,&status,0,0,0)==child&&status==0);
 CHECK(empty_group()&&notify_none()==0);return 0;
}
static int notify_finish(void)
{
 CHECK(S(28,cg_notify_alias,cg_notify_wd,0,0,0)==0&&notify_event(0x8000)==0);
 CHECK(S(28,cg_notify_alias,cg_notify_wd,0,0,0)==-22);
 CHECK(S(21,cg_notify_ep,2,cg_notify_fd,0,0)==0&&S(57,cg_notify_ep,0,0,0,0)==0);
 CHECK(S(57,cg_notify_fd,0,0,0,0)==0&&S(57,cg_notify_alias,0,0,0,0)==0);return 0;
}
