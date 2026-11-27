/* Read-only root diagnostics for rejected Linux signal frames. Successful
 * delivery/return never records user register contents. No native ABI fields. */
#include <sys/sysctl.h>
#include <sys/kauth.h>
#include <kern/locks.h>
struct rd_sig_failure {uint64_t sequence,pid,unique,kind,error,sp,pc,pstate,magic,size,terminator;};
static struct rd_sig_failure rd_sig_failures[64];
static uint64_t rd_sig_failure_sequence;
static LCK_GRP_DECLARE(rd_sig_failure_group,"rd_linux_badframes");
static LCK_SPIN_DECLARE(rd_sig_failure_lock,&rd_sig_failure_group);
static void rd_sig_trace_failure(proc_t p,unsigned kind,int error,uint64_t sp,uint64_t pc,
    uint64_t pstate,uint64_t magic,uint64_t size,uint64_t terminator)
{
    lck_spin_lock(&rd_sig_failure_lock);
    uint64_t seq=++rd_sig_failure_sequence;
    rd_sig_failures[(seq-1)%64]=(struct rd_sig_failure){seq,(uint64_t)proc_getpid(p),proc_uniqueid(p),kind,(uint64_t)error,sp,pc,pstate,magic,size,terminator};
    lck_spin_unlock(&rd_sig_failure_lock);
}
static int rd_sig_failure_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1,arg2,oidp)
    if(!req->p||kauth_cred_getuid(kauth_cred_get())!=0)return EPERM;
    struct rd_sig_failure *snapshot=kalloc_data(sizeof(rd_sig_failures),Z_WAITOK|Z_ZERO);
    if(!snapshot)return ENOMEM;
    char *text=kalloc_data(16384,Z_WAITOK|Z_ZERO);if(!text){kfree_data(snapshot,sizeof(rd_sig_failures));return ENOMEM;}
    lck_spin_lock(&rd_sig_failure_lock);uint64_t last=rd_sig_failure_sequence;
    memcpy(snapshot,rd_sig_failures,sizeof(rd_sig_failures));lck_spin_unlock(&rd_sig_failure_lock);
    size_t used=0;uint64_t first=last>64?last-63:1;
    for(uint64_t seq=first;seq<=last;seq++){
        struct rd_sig_failure *f=&snapshot[(seq-1)%64];
        int n=snprintf(text+used,16384-used,"LINUX_BADFRAME seq=%llu pid=%llu unique=%llu kind=%llu error=%llu sp=0x%llx pc=0x%llx pstate=0x%llx magic=0x%llx size=%llu terminator=0x%llx\n",f->sequence,f->pid,f->unique,f->kind,f->error,f->sp,f->pc,f->pstate,f->magic,f->size,f->terminator);
        if(n<0||(size_t)n>=16384-used)break;used+=(size_t)n;
    }
    int error=SYSCTL_OUT(req,text,used+1);kfree_data(text,16384);kfree_data(snapshot,sizeof(rd_sig_failures));return error;
}
SYSCTL_PROC(_kern,OID_AUTO,rdxnu_linux_badframes,CTLTYPE_STRING|CTLFLAG_RD|CTLFLAG_LOCKED,
    0,0,rd_sig_failure_sysctl,"A","Root-only rejected Linux signal frames");
