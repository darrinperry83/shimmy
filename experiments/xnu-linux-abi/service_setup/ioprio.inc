/* The supported Linux levels map to the actual XNU task I/O tiers. */
int
rd_linux_ioprio(proc_t p,int which,pid_t who,uint32_t priority,bool setting,int32_t *result)
{
    if(which<1||which>3||who<0)return EINVAL;
    if(which!=1||(who&&who!=rd_linux_pid_public(p,proc_getpid(p))))return ENOTSUP;
    enum {RD_IOPRIO_BE=2<<13,RD_IOPRIO_IDLE=3<<13};
    struct _iopol_param_t value={};
    if(!setting){
        int error=iopolicysys_disk(p,IOPOL_CMD_GET,IOPOL_SCOPE_PROCESS,0,&value);
        if(error)return error;
        switch(value.iop_policy){
        case IOPOL_IMPORTANT: case IOPOL_DEFAULT:*result=0;return 0;
        case IOPOL_STANDARD:*result=RD_IOPRIO_BE|4;return 0;
        case IOPOL_UTILITY:*result=RD_IOPRIO_BE|7;return 0;
        case IOPOL_THROTTLE:*result=RD_IOPRIO_IDLE;return 0;
        default:return ENOTSUP;
        }
    }
    int policy;
    switch(priority){
    case 0:policy=IOPOL_DEFAULT;break;
    case RD_IOPRIO_BE|4:policy=IOPOL_STANDARD;break;
    case RD_IOPRIO_BE|7:policy=IOPOL_UTILITY;break;
    case RD_IOPRIO_IDLE:policy=IOPOL_THROTTLE;break;
    default:
        if((priority>>13)<1||(priority>>13)>3)return EINVAL;
        return (priority>>13)==1&&!kauth_cred_issuser(kauth_cred_get())?EPERM:ENOTSUP;
    }
    return iopolicysys_disk(p,IOPOL_CMD_SET,IOPOL_SCOPE_PROCESS,policy,&value);
}
