/* Intercept only owned-domain identity operations; native Darwin and earlier
 * unbound Linux regression processes keep their existing native identities. */
bool rd_linux_uts_clone_requested(proc_t p)
{
    if(p!=current_proc()||!current_uthread()->rd_linux_enabled)return false;
    arm_saved_state_t *state=get_user_regs(current_thread());
    return get_saved_state_reg(state,8)==220&&(get_saved_state_reg(state,0)&RD_CLONE_NEWUTS);
}

static bool rd_linux_pid_dispatch(struct proc *p,arm_saved_state_t *state,uint64_t nr,int64_t *value)
{
    uint64_t a0=get_saved_state_reg(state,0),a1=get_saved_state_reg(state,1);
    uint64_t a2=get_saved_state_reg(state,2),a3=get_saved_state_reg(state,3),a4=get_saved_state_reg(state,4);
    int error=0;int32_t result[2]={0,0};proc_t target=PROC_NULL;pid_t native=0;
    if(nr==172||nr==178){*value=rd_linux_pid_public(p,proc_getpid(p));return true;}
    if(nr==173){*value=rd_linux_pid_parent(p);return true;}
    if(nr==96){rd_linux_machine_set_clear_tid(current_thread(),a0);*value=rd_linux_pid_public(p,proc_getpid(p));return true;}
    if(nr==220){
        bool new_uts=(a0&RD_CLONE_NEWUTS)!=0;
        if(!rd_linux_fork_flags(a0&~RD_CLONE_NEWUTS,a1)||(new_uts&&(a0&0x100))){
            *value=(a0&0x20000)?-22:-95;return true;
        }
        if(new_uts&&(error=rd_linux_uts_authorize(p))){*value=-rd_linux_errno(error);return true;}
        if(rd_linux_domain_closing(p)){*value=-3;return true;}
        error=rd_pidns_fork_error(p);
        if(error){*value=-rd_linux_errno(error);return true;}
        struct fork_args args={};error=fork(p,&args,result);
        if(error==EAGAIN&&rd_pidns_fork_error(p))error=ENOMEM;
        /* PID 1 belongs to the caller's namespace init. A child has its
         * native number in the parent's view even after a concurrent reap. */
        if(!error&&(a0&0x100000))(void)copyout(&result[0],a2,sizeof(result[0]));
    }else if(nr==129){
        if((int)a1<0||a1>64){*value=-22;return true;}
        int signal=a1?rd_linux_signal_native((unsigned)a1):0;
        if(a1&&!signal){
            if((int)a0<=0){*value=-95;return true;}
            target=rd_linux_pid_resolve(p,(pid_t)a0);if(!target){*value=-3;return true;}
            error=rd_linux_queue_signal(p,target,(unsigned)a1);proc_rele(target);*value=error?-rd_linux_errno(error):0;return true;
        }
        if((int)a0<=0){
            if((int)a0==INT32_MIN){*value=-22;return true;}
            /* Native group iteration retains permission/MAC checks. Its
             * callback below filters every target through the owned domain. */
            struct kill_args args={.pid=(int)a0,.signum=signal};
            error=kill(p,&args,result);*value=error?-rd_linux_errno(error):0;return true;
        }
        target=rd_linux_pid_resolve(p,(pid_t)a0);
        if(!target){*value=-3;return true;}
        if(!rd_linux_pid_signal_supported(target,signal))error=ENOTSUP;
        else{struct kill_args args={.pid=proc_getpid(target),.signum=signal};error=kill(p,&args,result);}
    }else if(nr==95){
        if((a3&~0x100000fULL)||!(a3&0xe)||a0>3||(a0==1&&((int)a1<=0||a1>INT32_MAX))){*value=-22;return true;}
        if(a0>1||(a3&0xa)||a4){*value=-95;return true;}
        if(a0==1)error=rd_linux_pid_selector(p,(pid_t)a1,&native,true);
        if(!error){struct waitid_nocancel_args args={.idtype=a0?P_PID:P_ALL,.id=a0?(id_t)native:0,.infop=a2,.options=WEXITED};
            if(a3&1)args.options|=WNOHANG;if(a3&0x1000000)args.options|=WNOWAIT;
            error=waitid_nocancel(p,&args,result);}
    }else if(nr==260){
        if(a2&~0xbULL){*value=-95;return true;}
        error=rd_linux_pid_selector(p,(pid_t)a0,&native,true);
        if(!error){struct wait4_nocancel_args args={.pid=native,.status=a1,.options=((a2&1)?WNOHANG:0)|((a2&2)?WUNTRACED:0)|((a2&8)?WCONTINUED:0),.rusage=a3};
            error=wait4_nocancel(p,&args,result);}
    }else if(nr==154||nr==155||nr==156||nr==261){
        if((int)a0<0){*value=nr==154?-22:-3;return true;}
        if(a0){target=rd_linux_pid_resolve(p,(pid_t)a0);if(!target){*value=-3;return true;}native=proc_getpid(target);}
        if(nr==154){pid_t group=0;error=(int)a1<0?EINVAL:rd_linux_pid_selector(p,(pid_t)a1,&group,false);
            if(!error){struct setpgid_args args={.pid=native,.pgid=group};error=setpgid(p,&args,result);}
        }else if(nr==155){struct getpgid_args args={.pid=native};error=getpgid(p,&args,result);if(!error)result[0]=rd_linux_pid_public(p,result[0]);}
        else if(nr==156){struct getsid_args args={.pid=native};error=getsid(p,&args,result);if(!error)result[0]=rd_linux_pid_public(p,result[0]);}
        else error=rd_linux_prlimit(p,native,(unsigned)a1,a2,a3);
    }else if(nr==157){struct setsid_args args={};error=setsid(p,&args,result);if(!error)result[0]=rd_linux_pid_public(p,result[0]);}
    else return false;
    if(target)proc_rele(target);
    *value=error?-rd_linux_errno(error):result[0];return true;
}
