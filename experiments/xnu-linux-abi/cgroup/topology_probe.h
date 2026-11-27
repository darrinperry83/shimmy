/* API mounts must remain attached through fresh pathname lookups. */
static int topology_mounts(void)
{
 for(unsigned cycle=0;cycle<2;cycle++){
  CHECK(S(40,"sysfs","/sys","sysfs",15,0)==0);
  long target=S(56,-100,"/sys/fs/cgroup",0x204000,0,0);CHECK(target>=0);
  char path[64]="/proc/self/fd/",reverse[24];unsigned at=14,count=0;U value=(U)target;
  do{reverse[count++]='0'+value%10;value/=10;}while(value);while(count)path[at++]=reverse[--count];path[at]=0;
  CHECK(S(40,"cgroup2",path,"cgroup2",14,"nsdelegate,memory_recursiveprot")==0);
  CHECK(S(57,target,0,0,0,0)==0);
  CHECK(S(34,-100,"/sys/fs",0755,0,0)==-17);
  CHECK(S(34,-100,"/sys/fs/cgroup",0755,0,0)==-17);
  CHECK(S(34,-100,"/sys/fs/cgroup/",0755,0,0)==-17);
  CHECK(S(34,-100,"/sys/fs/cgroup/.",0755,0,0)==-17);
  CHECK(S(34,-100,"/sys/fs/rdxnu-absent",0755,0,0)==-30);
  U info[16]={};CHECK(S(43,"/sys/fs/cgroup",info,0,0,0)==0&&info[0]==0x63677270);
  long made=S(34,-100,"/sys/fs/cgroup/rdxnu-topology",0755,0,0);
  if(made<0){char error[]="TOPOLOGY_MKDIR_ERRNO=000\n";unsigned e=(unsigned)-made;error[21]='0'+e/100%10;error[22]='0'+e/10%10;error[23]='0'+e%10;S(64,2,error,sizeof(error)-1,0,0);}
  CHECK(made==0);
  char text[128];CHECK(readfile("/sys/fs/cgroup/rdxnu-topology/cgroup.events",text,sizeof(text))>0&&contains(text,"populated 0\n"));
  long peer=S(220,17,0,0,0,0);CHECK(peer>=0);
  for(unsigned i=0;i<64;i++){
   CHECK(readfile("/sys/devices/system/cpu/online",text,sizeof(text))>0);
   CHECK(S(43,"/sys/fs/cgroup",info,0,0,0)==0&&info[0]==0x63677270);
  }
  if(!peer){S(94,0,0,0,0,0);for(;;){}}
  int status=-1;CHECK(S(260,peer,&status,0,0,0)==peer&&status==0);
  CHECK(S(39,"/sys",0,0,0,0)==-16);
  CHECK(S(35,-100,"/sys/fs/cgroup/rdxnu-topology",0x200,0,0)==0);
  CHECK(S(39,"/sys/fs/cgroup",0,0,0,0)==0);
  CHECK(S(43,"/sys/fs/cgroup",info,0,0,0)==0&&info[0]==0x62656572);
  CHECK(S(39,"/sys",0,0,0,0)==0);
 }
 static const char pass[]="LINUX_SYSFS_CGROUP_MOUNT_PASS\n";
 CHECK(S(64,1,pass,sizeof(pass)-1,0,0)==sizeof(pass)-1);return 0;
}
