/* Native acceptance fixture for original systemd -> agetty -> login -> bash.
 * Require two distinct root shells, the system bus and locale1 activation. */
#include <sys/proc.h>
#include <libproc.h>
static char rd_login_tail[32768];static size_t rd_login_used;
static unsigned rd_login_sent;static bool rd_login_seen[2],rd_login_bus_seen,rd_login_locale_seen;static pid_t rd_login_pid[2];
static bool rd_login_stop_requested;
static bool rd_login_pass(void){return rd_login_seen[0]&&rd_login_seen[1]&&rd_login_bus_seen&&rd_login_locale_seen;}
static void rd_login_observe(const char *bytes,size_t count)
{
 if(count>=sizeof(rd_login_tail))return;
 if(rd_login_used+count>=sizeof(rd_login_tail)){
  size_t drop=rd_login_used+count-sizeof(rd_login_tail)+1;
  memmove(rd_login_tail,rd_login_tail+drop,rd_login_used-drop);rd_login_used-=drop;
 }
 memcpy(rd_login_tail+rd_login_used,bytes,count);rd_login_used+=count;rd_login_tail[rd_login_used]=0;
 for(unsigned i=0;i<2;i++){
  /* The command sends this token in two separate words, so terminal input
   * echo cannot satisfy it. Do not depend on console CR/LF translation. */
  char marker[64];snprintf(marker,sizeof(marker),"RDXNU_SYSTEMD_LOGIN_%u",i+1);
  if(strstr(rd_login_tail,marker))rd_login_seen[i]=true;
 }
 if(strstr(rd_login_tail,"RDXNU_SYSTEMD_BUS_REPLY"))rd_login_bus_seen=true;
 if(strstr(rd_login_tail,"RDXNU_SYSTEMD_LOCALE_REPLY"))rd_login_locale_seen=true;
}
static int rd_login_progress(int master)
{
 if(rd_login_pass()){
  /* Signal once, then let the supervisor reap. Darwin may return EPERM for
   * a group containing only zombies; it is not a reason to signal it again. */
  if(!rd_login_stop_requested){if(kill(-child,SIGKILL)&&errno!=ESRCH)return -1;rd_login_stop_requested=true;}
  return 0;
 }
 if(rd_login_sent==2||(rd_login_sent==1&&!rd_login_seen[0]))return 0;
 /* Stock boot also starts noninteractive Bash scripts, including shadow's
  * /bin/sh. Wait for the console login prompt before sending commands. */
 if(!strstr(rd_login_tail,"[root@rdxnu-installer ~]# "))return 0;
 int mib[]={CTL_KERN,KERN_PROC,KERN_PROC_ALL,0};size_t bytes=0;
 if(sysctl(mib,4,NULL,&bytes,NULL,0))return -1;
 bytes+=32*sizeof(struct kinfo_proc);struct kinfo_proc *table=malloc(bytes);if(!table)return -1;
 if(sysctl(mib,4,table,&bytes,NULL,0)){free(table);return errno==ENOMEM?0:-1;}
 pid_t shell=0;
 size_t count_procs=bytes/sizeof(*table);
 for(size_t i=0;i<count_procs;i++){
  pid_t pid=table[i].kp_proc.p_pid;
  if(table[i].kp_eproc.e_ucred.cr_uid!=0||table[i].kp_eproc.e_tpgid!=pid||
     strcmp(table[i].kp_proc.p_comm,"bash")||(rd_login_sent&&pid==rd_login_pid[0]))continue;
  pid_t ancestor=table[i].kp_eproc.e_ppid;
  for(unsigned depth=0;ancestor!=child&&ancestor>1&&depth<8;depth++){
   pid_t next=0;for(size_t j=0;j<count_procs;j++)if(table[j].kp_proc.p_pid==ancestor){next=table[j].kp_eproc.e_ppid;break;}ancestor=next;
  }
  if(ancestor!=child)continue;
  char path[PROC_PIDPATHINFO_MAXSIZE];int length=proc_pidpath(pid,path,sizeof(path));
  static const char suffix[]="/usr/bin/bash";
  if(length>(int)sizeof(suffix)-1&&!strcmp(path+strlen(path)-(sizeof(suffix)-1),suffix)){shell=pid;break;}
 }
 free(table);if(!shell)return 0;
 const char *check_bus=rd_login_sent?
  "/usr/bin/busctl --system --timeout=3s --no-pager list >/dev/null && "
  "/usr/bin/busctl --system --timeout=3s call org.freedesktop.DBus /org/freedesktop/DBus "
  "org.freedesktop.DBus GetId >/dev/null && /usr/bin/systemctl --quiet is-active dbus.service && "
  "printf '%s%s\\n' RDXNU_SYSTEMD_ BUS_REPLY; "
  "locale=$(/usr/bin/busctl --system --timeout=8s get-property org.freedesktop.locale1 "
  "/org/freedesktop/locale1 org.freedesktop.locale1 Locale) && "
  "case \"$locale\" in 'as '*) /usr/bin/systemctl --quiet is-active systemd-localed.service && "
  "printf '%s%s\\n' RDXNU_SYSTEMD_ LOCALE_REPLY;; esac; ":"";
 char command[1024];int count=snprintf(command,sizeof(command),
  "%stest -o monitor && test \"$(/usr/bin/id -u)\" = 0 && "
  "printf '%%s%%s\\n' RDXNU_SYSTEMD_ LOGIN_%u; exit\n",check_bus,rd_login_sent+1);
 if(count<0||count>=(int)sizeof(command)||write(master,command,(size_t)count)!=count)return -1;
 rd_login_pid[rd_login_sent++]=shell;
 rd_login_tail[0]='\0';rd_login_used=0;
 return 0;
}
