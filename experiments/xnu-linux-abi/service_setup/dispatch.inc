int rd_linux_groups(proc_t,bool,int,user_addr_t,int32_t *);
int rd_linux_setidentity(proc_t,uint64_t,uint32_t,uint32_t,uint32_t);
int rd_linux_nanosleep(int,int,user_addr_t,user_addr_t);
int rd_linux_ioprio(proc_t,int,pid_t,uint32_t,bool,int32_t *);
static int64_t rd_linux_service_ioprio(proc_t p,arm_saved_state_t *state,bool setting)
{
    int32_t result=0;
    int error=rd_linux_ioprio(p,(int)get_saved_state_reg(state,0),(pid_t)get_saved_state_reg(state,1),
        (uint32_t)get_saved_state_reg(state,2),setting,&result);
    return error?-rd_linux_errno(error):result;
}
static int64_t rd_linux_service_sleep(arm_saved_state_t *state,uint64_t nr)
{
    uint64_t a=get_saved_state_reg(state,0),b=get_saved_state_reg(state,1);
    int error=nr==101?rd_linux_nanosleep(1,0,a,b):rd_linux_nanosleep((int)a,(int)b,
        get_saved_state_reg(state,2),get_saved_state_reg(state,3));
    return error?-rd_linux_errno(error):0;
}
static int64_t rd_linux_service_priority(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    int which=(int)get_saved_state_reg(state,0),who=(int)get_saved_state_reg(state,1);
    if(which<0||which>2)return -22;
    if(which)return -95; /* Never aggregate or renice host groups/users. */
    proc_t target=NULL;int native=0;
    if(who){target=rd_linux_pid_resolve(p,who);if(!target)return -3;native=proc_getpid(target);}
    int error;int32_t value=0;
    if(nr==141){struct getpriority_args args={.which=PRIO_PROCESS,.who=native};error=getpriority(p,&args,&value);}
    else{int nice=(int)get_saved_state_reg(state,2);nice=MAX(-20,MIN(19,nice));
        struct setpriority_args args={.which=PRIO_PROCESS,.who=native,.prio=nice};error=setpriority(p,&args,&value);}
    if(target)proc_rele(target);
    if(error)return -rd_linux_errno(error);
    if(nr==141)return value>19?-95:20-value;
    return 0;
}
/* Native credentials, including saved IDs, MAC authorization, task security
 * tokens and set-id taint. Never report a uid drop while retaining root. */
static int64_t rd_linux_identity(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    int error=rd_linux_setidentity(p,nr,(uint32_t)get_saved_state_reg(state,0),
        (uint32_t)get_saved_state_reg(state,1),(uint32_t)get_saved_state_reg(state,2));
    return error?-rd_linux_errno(error):0;
}
static int64_t rd_linux_service_setup(proc_t p,arm_saved_state_t *state,uint64_t nr)
{
    int32_t result=0;int error=rd_linux_groups(p,nr==159,
        (int)get_saved_state_reg(state,0),get_saved_state_reg(state,1),&result);
    return error?-rd_linux_errno(error):result;
}
