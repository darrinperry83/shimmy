int rd_linux_pending(struct proc *,user_addr_t,uint64_t);
int rd_linux_pdeath_control(struct proc *,bool,unsigned,user_addr_t);
static int64_t rd_linux_lifecycle(struct proc *p,arm_saved_state_t *state)
{
    uint64_t op=get_saved_state_reg(state,0),argument=get_saved_state_reg(state,1);
    if(op==1&&argument>64)return -22;
    int error=rd_linux_pdeath_control(p,op==1,op==1?(unsigned)argument:0,op==2?argument:0);
    return error?-rd_linux_errno(error):0;
}
