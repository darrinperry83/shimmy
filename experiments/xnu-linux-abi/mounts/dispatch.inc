/* Linux mount and terminal ABI, backed by actual native kernel objects. */
#include <sys/time.h>
static int rd_linux_signal_native(unsigned);
int rd_linux_getcwd(struct proc *,user_addr_t,uint64_t,user_ssize_t *);
int rd_linux_terminal_ioctl(struct proc *,int,uint32_t,user_addr_t);
void rd_linux_mount_error(struct proc *,uint64_t,int64_t,uint64_t);
int rd_linux_getdents(struct proc *,int,user_addr_t,size_t,user_ssize_t *);
int rd_linux_mount_authorize(struct proc *);
int rd_linux_bind_propagation(proc_t,user_addr_t,uint64_t,bool);
int rd_linux_bind_tree(proc_t,user_addr_t,user_addr_t);
int rd_linux_move_mount_path(proc_t,user_addr_t,user_addr_t);
int rd_linux_bind_mount(proc_t,user_addr_t,user_addr_t);
bool rd_linux_has_mount_view(proc_t);
int rd_linux_mntview_tmpfs(proc_t,user_addr_t,user_addr_t,uint64_t);
int rd_linux_sysinfo(struct proc *,user_addr_t);
int rd_linux_set_uts_name(proc_t,user_addr_t,int,bool);
int rd_linux_setns(proc_t,int,int);
int rd_linux_mount_pts(struct proc *,user_addr_t,user_addr_t,uint64_t);
int rd_linux_mount_devices(struct proc *,user_addr_t,user_addr_t,uint64_t);
int rd_linux_mount_tmpfs(struct proc *,user_addr_t,user_addr_t,uint64_t);
int rd_linux_mount_runtime(struct proc *,user_addr_t,user_addr_t,uint64_t,bool);
int rd_linux_mount_cgroup(struct proc *,user_addr_t,user_addr_t,uint64_t);
int rd_linux_remount(struct proc *,user_addr_t,user_addr_t,uint64_t);
int rd_linux_unmount_tmpfs(struct proc *,user_addr_t,uint64_t);
/* Linux pselect6's fd sets use 64-bit words; native select uses 32-bit
 * words. They have identical bit order, but Linux also clears its padded tail.
 * Replacement masks use native signal identities for the supported signals;
 * real-time signals and caught signal frames remain outside this batch. */
int rd_linux_pselect_native(proc_t,struct pselect_nocancel_args *,bool,sigset_t,int32_t *);
static int64_t rd_linux_terminal_select(proc_t p,arm_saved_state_t *state)
{
    uint64_t count=get_saved_state_reg(state,0);if(count>INT32_MAX)return -22;
    user_addr_t sets[3]={get_saved_state_reg(state,1),get_saved_state_reg(state,2),get_saved_state_reg(state,3)};
    user_addr_t ts=get_saved_state_reg(state,4),mask=get_saved_state_reg(state,5);
    struct {uint64_t address,bytes;} sigs={};int error;
    sigset_t native_mask=0;
    if(mask){error=copyin(mask,&sigs,sizeof(sigs));if(error)return -rd_linux_errno(error);
        if(sigs.address){uint64_t bits=0;if(sigs.bytes!=8)return -22;
            if(copyin(sigs.address,&bits,sizeof(bits)))return -14;
            bits&=~((1ULL<<8)|(1ULL<<18));
            for(unsigned i=1;i<=64;i++)if(bits&(1ULL<<(i-1))){int sig=rd_linux_signal_native(i);if(!sig)return -95;native_mask|=sigmask(sig);}
        }
    }
    struct {int64_t sec,nsec;} duration={};uint64_t start=0,requested=0;
    if(ts){error=copyin(ts,&duration,sizeof(duration));if(error)return -rd_linux_errno(error);
        if(duration.sec<0||duration.nsec<0||duration.nsec>=1000000000)return -22;
        if((uint64_t)duration.sec>(UINT64_MAX-duration.nsec)/1000000000ULL)return -95;
        requested=(uint64_t)duration.sec*1000000000ULL+duration.nsec;absolutetime_to_nanoseconds(mach_absolute_time(),&start);}
    struct pselect_nocancel_args args={.nd=(int)count,.in=sets[0],.ou=sets[1],.ex=sets[2],.ts=ts,.mask=0};int32_t result=0;
    error=rd_linux_pselect_native(p,&args,sigs.address!=0,native_mask,&result);
    if(!error&&((count+31)/32!=((count+63)/64)*2)){
        uint32_t zero=0;size_t offset=((count+31)/32)*4;
        for(unsigned i=0;i<3;i++)if(sets[i]&&(error=copyout(&zero,sets[i]+offset,sizeof(zero))))break;
    }
    if(ts&&(!error||error==EINTR||error==ERESTART)){uint64_t end=0;absolutetime_to_nanoseconds(mach_absolute_time(),&end);
        uint64_t left=end-start<requested?requested-(end-start):0;duration.sec=left/1000000000ULL;duration.nsec=left%1000000000ULL;
        if(copyout(&duration,ts,sizeof(duration)))error=EFAULT;}
    if(error==ERESTART)error=EINTR;return error?-rd_linux_errno(error):result;
}
static int64_t
rd_linux_fallocate(struct proc *p, int fd, int64_t offset, int64_t length)
{
    struct fileproc *fp = NULL;
    int error = fp_lookup(p, fd, &fp, 0);
    if (error) return -rd_linux_errno(error);
    int64_t result = -95;
    if (offset < 0 || length <= 0) result = -22;
    else if (!(fp->fp_glob->fg_flag & FWRITE)) result = -9;
    else if (FILEGLOB_DTYPE(fp->fp_glob) == DTYPE_VNODE &&
             vnode_isfifo((vnode_t)fp_get_data(fp))) result = -29;
    else if (FILEGLOB_DTYPE(fp->fp_glob) == DTYPE_PIPE) result = -29;
    else if (offset > INT64_MAX - length) result = -27;
    /* The backing VFS has no logical-range allocation and growth
     * transaction exposed here. Let libc handle filesystem fallback. */
    fp_drop(p, fd, fp, 0);
    return result;
}

static int64_t rd_linux_mount_dispatch_inner(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    user_addr_t a0=get_saved_state_reg(state,0),a1=get_saved_state_reg(state,1);
    if(nr==179){int e=rd_linux_sysinfo(p,a0);return e?-rd_linux_errno(e):0;}
    if(nr==169){
        int e=0;if(a0){struct timeval native;microtime(&native);struct {int64_t sec,usec;} now={native.tv_sec,native.tv_usec};e=copyout(&now,a0,sizeof(now));}
        if(!e&&a1){struct gettimeofday_args args={.tp=0,.tzp=a1,.mach_absolute_time=0};int32_t result=0;e=gettimeofday(p,&args,&result);}
        return e?-rd_linux_errno(e):0;
    }
    if(nr==148||nr==150){
        kauth_cred_t cred=kauth_cred_proc_ref(p);uint32_t ids[3];
        if(nr==148){ids[0]=kauth_cred_getruid(cred);ids[1]=kauth_cred_getuid(cred);ids[2]=kauth_cred_getsvuid(cred);}
        else{ids[0]=kauth_cred_getrgid(cred);ids[1]=kauth_cred_getgid(cred);ids[2]=kauth_cred_getsvgid(cred);}kauth_cred_unref(&cred);
        int e=copyout(&ids[0],a0,sizeof(ids[0]));if(!e)e=copyout(&ids[1],a1,sizeof(ids[1]));if(!e)e=copyout(&ids[2],get_saved_state_reg(state,2),sizeof(ids[2]));return e?-rd_linux_errno(e):0;
    }
    if(nr==72)return rd_linux_terminal_select(p,state);
    if(nr==17){user_ssize_t result=0;int e=rd_linux_getcwd(p,a0,a1,&result);return e?-rd_linux_errno(e):result;}
    if(nr==61){user_ssize_t result=0;int e=rd_linux_getdents(p,(int)a0,a1,get_saved_state_reg(state,2),&result);return e?-rd_linux_errno(e):result;}
    if(nr==35){uint64_t flags=get_saved_state_reg(state,2);if(flags&~0x200ULL)return -22;struct unlinkat_args args={.fd=(int)a0==-100?AT_FDCWD:(int)a0,.path=a1,.flag=flags?AT_REMOVEDIR:0};int32_t result;int e=unlinkat(p,&args,&result);return e?-rd_linux_errno(e):0;}
    if(nr==46){struct ftruncate_args args={.fd=(int)a0,.length=(off_t)a1};int32_t result;int e=ftruncate(p,&args,&result);return e?-rd_linux_errno(e):0;}
    if(nr==47)return rd_linux_fallocate(p,(int)a0,(int64_t)get_saved_state_reg(state,2),
        (int64_t)get_saved_state_reg(state,3));
    if(nr==43){struct statfs64_args args={.path=a0,.buf=a1};int32_t result;int e=statfs64(p,&args,&result);return e?-rd_linux_errno(e):0;}
    if(nr==44){struct fstatfs64_args args={.fd=(int)a0,.buf=a1};int32_t result;int e=fstatfs64(p,&args,&result);return e?-rd_linux_errno(e):0;}
    if(nr==39){int e=rd_linux_unmount_tmpfs(p,a0,a1);return e?-rd_linux_errno(e):0;}
    int e=rd_linux_mount_authorize(p);if(e)return -rd_linux_errno(e);
    uint64_t flags=get_saved_state_reg(state,3);
    if(flags==8192){
        e=rd_linux_move_mount_path(p,a0,a1);return e?-rd_linux_errno(e):0;
    }
    const uint64_t recursive=1ULL<<14, unbindable=1ULL<<17, make_private=1ULL<<18,
        make_slave=1ULL<<19, make_shared=1ULL<<20;
    uint64_t propagation=flags&(unbindable|make_private|make_slave|make_shared);
    if(propagation){
        if((propagation&(propagation-1))||(flags&~(propagation|recursive)))return -22;
        bool private_view=rd_linux_has_mount_view(p);
        if((propagation!=make_private||flags&recursive)&&
            !(private_view&&(propagation==make_private||propagation==make_slave||propagation==make_shared)))return -95;
        e=rd_linux_bind_propagation(p,a1,propagation,(flags&recursive)!=0);return e?-rd_linux_errno(e):0;
    }
    if(flags&32){e=rd_linux_remount(p,a1,get_saved_state_reg(state,4),flags);return e?-rd_linux_errno(e):0;}
    if(flags&4096){
        if(flags==(4096|recursive)&&rd_linux_has_mount_view(p)){
            e=rd_linux_bind_tree(p,a0,a1);return e?-rd_linux_errno(e):0;
        }
        if(flags!=4096)return -95;
        e=rd_linux_bind_mount(p,a0,a1);return e?-rd_linux_errno(e):0;
    }
    char source[MAXPATHLEN];size_t length=0;
    if(a0&&(e=copyinstr(a0,source,sizeof(source),&length)))return -rd_linux_errno(e);
    char type[32];length=0;
    e=copyinstr(get_saved_state_reg(state,2),type,sizeof(type),&length);
    if(e)return -rd_linux_errno(e);
    if(rd_linux_has_mount_view(p)){
        if(strcmp(type,"tmpfs"))return -95;
        e=rd_linux_mntview_tmpfs(p,a1,get_saved_state_reg(state,4),flags);
        return e?-rd_linux_errno(e):0;
    }
    if(!strcmp(type,"cgroup2")){e=rd_linux_mount_cgroup(p,a1,get_saved_state_reg(state,4),flags);return e?-rd_linux_errno(e):0;}
    if(!strcmp(type,"proc")||!strcmp(type,"sysfs")){e=rd_linux_mount_runtime(p,a1,get_saved_state_reg(state,4),flags,!strcmp(type,"sysfs"));return e?-rd_linux_errno(e):0;}
    if(!strcmp(type,"devpts")){e=rd_linux_mount_pts(p,a1,get_saved_state_reg(state,4),flags);return e?-rd_linux_errno(e):0;}
    if(!strcmp(type,"devtmpfs")){e=rd_linux_mount_devices(p,a1,get_saved_state_reg(state,4),flags);return e?-rd_linux_errno(e):0;}
    if(strcmp(type,"tmpfs"))return -19; /* No such filesystem, never synthetic success. */
    e=rd_linux_mount_tmpfs(p,a1,get_saved_state_reg(state,4),get_saved_state_reg(state,3));
    return e?-rd_linux_errno(e):0;
}
void rd_linux_mount_command_begin(void);
void rd_linux_mount_command_end(void);
static int64_t rd_linux_mount_dispatch(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    bool topology=nr==39||nr==40;if(topology)rd_linux_mount_command_begin();
    int64_t result=rd_linux_mount_dispatch_inner(p,state,nr);
    if(topology)rd_linux_mount_command_end();return result;
}
