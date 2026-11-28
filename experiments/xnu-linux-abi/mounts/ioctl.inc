/* Linux terminal ABI at the entry boundary; XNU owns the terminal state.
 * Keep this separate from the filesystem backend so inherited native terminal
 * descriptors and Linux devpts descriptors use the same implementation. */
#include <sys/termios.h>
#include <sys/ttycom.h>
#include <sys/filio.h>
#define RD_TIOCGPTN _IOR('R',110,int)
#define RD_TIOCSPTLCK _IOW('R',111,int)
#define RD_TIOCGPTLCK _IOR('R',112,int)
pid_t rd_linux_pid_public(proc_t,pid_t);
int rd_linux_pid_selector(proc_t,pid_t,pid_t *,bool);
struct rd_lx_termios {uint32_t in,out,control,local;uint8_t line,cc[19];};
_Static_assert(sizeof(struct rd_lx_termios)==36,"Linux kernel termios ABI");
struct rd_lx_termios2 {struct rd_lx_termios base;uint32_t in_speed,out_speed;};
_Static_assert(sizeof(struct rd_lx_termios2)==44,"Linux kernel termios2 ABI");
struct rd_tty_flag {uint32_t lx;tcflag_t native;};
static const struct rd_tty_flag rd_tty_input[]={
    {1,IGNBRK},{2,BRKINT},{4,IGNPAR},{8,PARMRK},{16,INPCK},{32,ISTRIP},
    {64,INLCR},{128,IGNCR},{256,ICRNL},{1024,IXON},{2048,IXANY},{4096,IXOFF},{8192,IMAXBEL},{16384,IUTF8}};
static const struct rd_tty_flag rd_tty_output[]={
    {1,OPOST},{4,ONLCR},{8,OCRNL},{16,ONOCR},{32,ONLRET}};
static const struct rd_tty_flag rd_tty_control[]={
    {64,CSTOPB},{128,CREAD},{256,PARENB},{512,PARODD},{1024,HUPCL},{2048,CLOCAL},
    {0x80000000U,CRTSCTS}};
static const struct rd_tty_flag rd_tty_local[]={
    {1,ISIG},{2,ICANON},{8,ECHO},{16,ECHOE},{32,ECHOK},{64,ECHONL},
    {128,NOFLSH},{256,TOSTOP},{512,ECHOCTL},{1024,ECHOPRT},{2048,ECHOKE},
    {4096,FLUSHO},{16384,PENDIN},{32768,IEXTEN},{65536,EXTPROC}};
static const int rd_tty_cc[]={VINTR,VQUIT,VERASE,VKILL,VEOF,VTIME,VMIN,-1,VSTART,VSTOP,VSUSP,VEOL,VREPRINT,VDISCARD,VWERASE,VLNEXT,VEOL2,-1,-1};
static const struct {uint32_t lx;speed_t native;} rd_tty_speeds[]={
    {0,B0},{1,B50},{2,B75},{3,B110},{4,B134},{5,B150},{6,B200},{7,B300},
    {8,B600},{9,B1200},{10,B1800},{11,B2400},{12,B4800},{13,B9600},{14,B19200},{15,B38400},
    {0x1001,B57600},{0x1002,B115200},{0x1003,B230400}};
#define RD_TTY_COUNT(a) (sizeof(a)/sizeof((a)[0]))
static uint32_t rd_tty_flags_to_linux(tcflag_t native,const struct rd_tty_flag *map,size_t count)
{uint32_t result=0;for(size_t i=0;i<count;i++)if((native&map[i].native)==map[i].native)result|=map[i].lx;return result;}
static bool rd_tty_flags_to_native(uint32_t lx,tcflag_t *out,const struct rd_tty_flag *map,size_t count)
{*out=0;for(size_t i=0;i<count;i++)if(lx&map[i].lx){*out|=map[i].native;lx&=~map[i].lx;}return lx==0;}
static int rd_tty_to_linux(const struct termios *t,struct rd_lx_termios *l,uint32_t *in_rate,uint32_t *out_rate)
{
    bzero(l,sizeof(*l));
    l->in=rd_tty_flags_to_linux(t->c_iflag,rd_tty_input,RD_TTY_COUNT(rd_tty_input));
    l->out=rd_tty_flags_to_linux(t->c_oflag,rd_tty_output,RD_TTY_COUNT(rd_tty_output));
    l->control=rd_tty_flags_to_linux(t->c_cflag,rd_tty_control,RD_TTY_COUNT(rd_tty_control));
    l->local=rd_tty_flags_to_linux(t->c_lflag,rd_tty_local,RD_TTY_COUNT(rd_tty_local));
    l->control|=((t->c_cflag&CSIZE)/CS6)*16;
    bool output=false,input=t->c_ispeed==0||t->c_ispeed==t->c_ospeed;
    for(size_t i=0;i<RD_TTY_COUNT(rd_tty_speeds);i++){
        if(t->c_ospeed==rd_tty_speeds[i].native){l->control|=rd_tty_speeds[i].lx;output=true;}
        if(!input&&t->c_ispeed==rd_tty_speeds[i].native){l->control|=rd_tty_speeds[i].lx<<16;input=true;}
    }
    if(!output){if(!out_rate)return ENOTSUP;l->control|=0x1000;}
    if(!input){if(!in_rate)return ENOTSUP;l->control|=0x10000000;}
    if(in_rate)*in_rate=(uint32_t)t->c_ispeed;if(out_rate)*out_rate=(uint32_t)t->c_ospeed;
    for(unsigned i=0;i<19;i++)if(rd_tty_cc[i]>=0){uint8_t c=t->c_cc[rd_tty_cc[i]];l->cc[i]=(i!=5&&i!=6&&c==_POSIX_VDISABLE)?0:c;}
    return 0;
}
static int rd_tty_to_native(const struct rd_lx_termios *l,struct termios *t,const uint32_t *in_rate,const uint32_t *out_rate)
{
    if(l->line)return ENOTSUP;
    bzero(t,sizeof(*t));
    if(!rd_tty_flags_to_native(l->in,&t->c_iflag,rd_tty_input,RD_TTY_COUNT(rd_tty_input))||
       !rd_tty_flags_to_native(l->out,&t->c_oflag,rd_tty_output,RD_TTY_COUNT(rd_tty_output))||
       !rd_tty_flags_to_native(l->control&~(0x100fU|0x100f0000U|0x30U),&t->c_cflag,rd_tty_control,RD_TTY_COUNT(rd_tty_control))||
       !rd_tty_flags_to_native(l->local,&t->c_lflag,rd_tty_local,RD_TTY_COUNT(rd_tty_local)))return ENOTSUP;
    t->c_cflag|=((l->control>>4)&3)*CS6;
    uint32_t output=l->control&0x100f,input=(l->control>>16)&0x100f;if(!input)input=output;
    bool have_output=false,have_input=false;
    for(size_t i=0;i<RD_TTY_COUNT(rd_tty_speeds);i++){
        if(output==rd_tty_speeds[i].lx){t->c_ospeed=rd_tty_speeds[i].native;have_output=true;}
        if(input==rd_tty_speeds[i].lx){t->c_ispeed=rd_tty_speeds[i].native;have_input=true;}
    }
    if(output==0x1000&&out_rate){t->c_ospeed=*out_rate;have_output=true;}
    if(input==0x1000&&in_rate){t->c_ispeed=((l->control>>16)&0x100f)?*in_rate:t->c_ospeed;have_input=true;}
    if(!have_output||!have_input)return ENOTSUP;
    memset(t->c_cc,_POSIX_VDISABLE,sizeof(t->c_cc));
    for(unsigned i=0;i<19;i++)if(rd_tty_cc[i]>=0)t->c_cc[rd_tty_cc[i]]=(i!=5&&i!=6&&!l->cc[i])?_POSIX_VDISABLE:l->cc[i];
    return 0;
}
pid_t rd_linux_pid_public(proc_t,pid_t);
int rd_linux_pid_selector(proc_t,pid_t,pid_t *,bool);
int rd_linux_pidfd_info(proc_t,int,uint32_t,user_addr_t);
int rd_linux_interface_ioctl(proc_t,int,uint32_t,user_addr_t);
int rd_linux_terminal_ioctl(proc_t p,int fd,uint32_t request,user_addr_t address)
{
    if ((request & 0xc000ffffU) == 0xc000ff0bU) return rd_linux_pidfd_info(p,fd,request,address);
    if (request==0x8910 || request==0x8933) return rd_linux_interface_ioctl(p,fd,request,address);
    struct fileproc *fp=NULL;int error=fp_lookup(p,fd,&fp,0);if(error)return error;
    if(!(fp->f_flag&(FREAD|FWRITE))){fp_drop(p,fd,fp,0);return EBADF;}
    struct vfs_context ctx=*vfs_context_current();ctx.vc_ucred=fp->fp_glob->fg_cred;
    union {struct termios native;struct winsize size;int integer;} data={};
    struct rd_lx_termios lx={};struct rd_lx_termios2 lx2={};u_long command=0;size_t bytes=0;bool input=false,output=false,termios=false,extended=false;
    switch(request){
    case 0x802c542a:extended=true;command=TIOCGETA;output=true;termios=true;break;
    case 0x402c542b:case 0x402c542c:case 0x402c542d:extended=true;command=request==0x402c542b?TIOCSETA:request==0x402c542c?TIOCSETAW:TIOCSETAF;input=true;termios=true;break;
    case 0x5401:command=TIOCGETA;output=true;termios=true;break;
    case 0x5402:case 0x5403:case 0x5404:command=request==0x5402?TIOCSETA:request==0x5403?TIOCSETAW:TIOCSETAF;input=true;termios=true;break;
    case 0x5413:command=TIOCGWINSZ;bytes=sizeof(struct winsize);output=true;break;
    case 0x5414:command=TIOCSWINSZ;bytes=sizeof(struct winsize);input=true;break;
    case 0x80045430:command=RD_TIOCGPTN;bytes=sizeof(int);output=true;break;
    case 0x40045431:command=RD_TIOCSPTLCK;bytes=sizeof(int);input=true;break;
    case 0x80045439:command=RD_TIOCGPTLCK;bytes=sizeof(int);output=true;break;
    case 0x541b:command=FIONREAD;bytes=sizeof(int);output=true;break;
    case 0x5411:command=TIOCOUTQ;bytes=sizeof(int);output=true;break;
    case 0x5421:command=FIONBIO;bytes=sizeof(int);input=true;break;
    case 0x540c:command=TIOCEXCL;break;case 0x540d:command=TIOCNXCL;break;
    /* Linux's force flag also permits ordinary acquisition of an unowned
     * terminal. Always try XNU's ownership checks. Stealing another session's
     * tty remains refused by the native implementation; never fake success. */
    case 0x540e:if(address>1){error=EINVAL;goto done;}command=TIOCSCTTY;break;
    case 0x5422:command=TIOCNOTTY;break;
    case 0x540f:command=TIOCGPGRP;bytes=sizeof(int);output=true;break;
    case 0x5410:command=TIOCSPGRP;bytes=sizeof(int);input=true;break;
    case 0x5409:if(!address){error=ENOTSUP;goto done;}command=TIOCDRAIN;break;
    case 0x540b:if(address>2){error=EINVAL;goto done;}command=TIOCFLUSH;data.integer=address==0?FREAD:address==1?FWRITE:FREAD|FWRITE;break;
    default:error=ENOTTY;goto done;
    }
    if(input){
        if(termios){if(extended){error=copyin(address,&lx2,sizeof(lx2));lx=lx2.base;}else error=copyin(address,&lx,sizeof(lx));}
        else error=copyin(address,&data,bytes);if(error)goto done;
        if(termios&&(error=rd_tty_to_native(&lx,&data.native,extended?&lx2.in_speed:NULL,extended?&lx2.out_speed:NULL)))goto done;
    }
    if(request==0x5410){pid_t group=0;if(data.integer<=0){error=EINVAL;goto done;}
        error=rd_linux_pid_selector(p,data.integer,&group,false);if(error)goto done;data.integer=group;}
#if CONFIG_MACF
    error=mac_file_check_ioctl(ctx.vc_ucred,fp->fp_glob,command);if(error)goto done;
#endif
    if(command==FIONBIO){if(data.integer)os_atomic_or(&fp->f_flag,FNONBLOCK,relaxed);else os_atomic_andnot(&fp->f_flag,FNONBLOCK,relaxed);}
    /* Native fo_ioctl drops this lock around the file operation, then takes
     * it again. Retain the fileproc throughout, exactly as native ioctl does. */
    proc_fdlock(p);error=fo_ioctl(fp,command,(caddr_t)&data,&ctx);proc_fdunlock(p);if(error)goto done;
    if(output){if(request==0x540f)data.integer=rd_linux_pid_public(p,data.integer);
        if(termios){error=rd_tty_to_linux(&data.native,&lx,extended?&lx2.in_speed:NULL,extended?&lx2.out_speed:NULL);
            if(!error){if(extended){lx2.base=lx;error=copyout(&lx2,address,sizeof(lx2));}else error=copyout(&lx,address,sizeof(lx));}}
        else error=copyout(&data,address,bytes);}
done:fp_drop(p,fd,fp,0);return error;
}

/* Preserve the Linux trap's kernel stack while waiting. Native BSD select's
 * syscall-return continuation cannot return through our Linux SVC dispatcher.
 * A temporary mask uses XNU's real pending-signal/waitq machinery, then restores
 * on every exit; caught Linux signal frames are still explicitly unsupported. */
int rd_linux_pselect_native(proc_t p,struct pselect_nocancel_args *args,
    bool replace,sigset_t mask,int32_t *result)
{
    struct uthread *ut=current_uthread();sigset_t saved=ut->uu_sigmask;
    if(replace){ut->uu_sigmask=mask&~sigcantmask;signal_setast(current_thread());}
    int error=pselect_nocancel(p,args,result);
    if(replace){ut->uu_sigmask=saved;signal_setast(current_thread());}
    return error;
}
