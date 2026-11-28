#define _GNU_SOURCE
/* Diagnostic only: original Arch login PAM configuration. Never bypass a
 * module or change account policy in order to obtain a shell. */
#include <security/pam_appl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <pwd.h>
#include <shadow.h>
#include <errno.h>
/* Expose diagnostic messages even before a /dev/log service is running. */
void vsyslog(int priority,const char *format,va_list args)
{fprintf(stderr,"PAM_SYSLOG priority=%d ",priority);vfprintf(stderr,format,args);fputc('\n',stderr);}
void syslog(int priority,const char *format,...)
{va_list args;va_start(args,format);vsyslog(priority,format,args);va_end(args);}
void __vsyslog_chk(int priority,int flag,const char *format,va_list args)
{(void)flag;vsyslog(priority,format,args);}
void __syslog_chk(int priority,int flag,const char *format,...)
{(void)flag;va_list args;va_start(args,format);vsyslog(priority,format,args);va_end(args);}
static int conversation(int count,const struct pam_message **messages,struct pam_response **responses,void *data)
{
 (void)responses;(void)data;
 for(int i=0;i<count;i++)fprintf(stderr,"PAM_CONVERSATION style=%d text=%s\n",messages[i]->msg_style,messages[i]->msg);
 return PAM_CONV_ERR;
}
static void show(pam_handle_t *handle,const char *stage,int result)
{printf("PAM_STAGE stage=%s result=%d message=%s\n",stage,result,pam_strerror(handle,result));fflush(stdout);}
int main(void)
{
 setvbuf(stdout,NULL,_IONBF,0);
 errno=0;struct passwd *pw=getpwnam("root");printf("PAM_DATABASE passwd_found=%d errno=%d\n",pw!=NULL,errno);
 errno=0;struct spwd *sp=getspnam("root");printf("PAM_DATABASE shadow_found=%d errno=%d\n",sp!=NULL,errno);
 int pipefd[2];if(pipe(pipefd))return 2;pid_t child=fork();if(child<0)return 2;
 if(!child){close(pipefd[1]);if(dup2(pipefd[0],0)<0)_exit(201);close(pipefd[0]);execl("/usr/bin/unix_chkpwd","unix_chkpwd","root","chkexpiry",NULL);perror("CHKPWD_EXEC");_exit(202);}
 close(pipefd[0]);close(pipefd[1]);int status=0;if(waitpid(child,&status,0)!=child)return 2;
 printf("PAM_DIRECT_HELPER status=%d\n",status);
 struct pam_conv conv={conversation,NULL};pam_handle_t *handle=NULL;
 int result=pam_start("login","root",&conv,&handle);show(handle,"start",result);if(result)return 1;
 show(handle,"tty",pam_set_item(handle,PAM_TTY,"console"));
 show(handle,"ruser",pam_set_item(handle,PAM_RUSER,"root"));
 result=pam_acct_mgmt(handle,0);show(handle,"account",result);
 show(handle,"establish",pam_setcred(handle,PAM_ESTABLISH_CRED));
 int opened=pam_open_session(handle,0);show(handle,"open_session",opened);
 if(!opened)show(handle,"close_session",pam_close_session(handle,0));
 show(NULL,"end",pam_end(handle,result));return result||opened?1:0;
}
