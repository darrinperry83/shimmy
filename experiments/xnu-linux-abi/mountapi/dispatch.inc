int rd_linux_open_tree(proc_t,int,user_addr_t,uint64_t,int32_t *);
int rd_linux_fsopen(proc_t,user_addr_t,uint64_t,int32_t *);
int rd_linux_fsconfig(proc_t,int,uint64_t,user_addr_t,user_addr_t,int64_t);
int rd_linux_fsmount(proc_t,int,uint64_t,uint64_t,int32_t *);
int rd_linux_move_mount(proc_t,int,user_addr_t,int,user_addr_t,uint64_t);
int rd_linux_mount_setattr(proc_t,int,user_addr_t,uint64_t,user_addr_t,uint64_t);
static int64_t rd_linux_mountapi_dispatch(proc_t p,arm_saved_state_t *s,uint64_t nr)
{
    uint64_t a=get_saved_state_reg(s,0),b=get_saved_state_reg(s,1),c=get_saved_state_reg(s,2);
    uint64_t d=get_saved_state_reg(s,3),e=get_saved_state_reg(s,4);int32_t result=0;int error;
    if(nr==428){
        rd_linux_mount_command_begin();
        error=rd_linux_open_tree(p,(int)a==-100?AT_FDCWD:(int)a,b,c,&result);
        rd_linux_mount_command_end();
    }
    else if(nr==430)error=rd_linux_fsopen(p,a,(unsigned)b,&result);
    else if(nr==431)error=rd_linux_fsconfig(p,(int)a,(unsigned)b,c,d,(int)e);
    else if(nr==432)error=rd_linux_fsmount(p,(int)a,(unsigned)b,(unsigned)c,&result);
    else if(nr==442){
        rd_linux_mount_command_begin();
        error=rd_linux_mount_setattr(p,(int)a,b,c,d,e);
        rd_linux_mount_command_end();
    }
    else {rd_linux_mount_command_begin();error=rd_linux_move_mount(p,(int)a,b,(int)c,d,(unsigned)e);rd_linux_mount_command_end();}
    return error?-rd_linux_errno(error):result;
}
