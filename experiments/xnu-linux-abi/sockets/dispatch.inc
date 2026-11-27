int rd_linux_socket_errno(int error){return rd_linux_errno(error);}
int64_t rd_linux_socket_call(struct proc *,uint64_t,const uint64_t [6]);
static int64_t rd_linux_socket_dispatch(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{uint64_t args[6];for(unsigned i=0;i<6;i++)args[i]=get_saved_state_reg(state,i);return rd_linux_socket_call(p,nr,args);}
