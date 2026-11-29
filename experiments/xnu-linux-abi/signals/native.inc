/* Native psignal/psig owns pending signals, dispositions and delivery ordering.
 * This boundary only constructs/restores the Linux AArch64 user frame. */
#include <sys/resourcevar.h>
#include <kern/rdxnu_linux_state.h>
#include <kern/rdxnu_linux_signal_abi.h>
/* Linux exposes EL0 NZCV, SSBS, DIT and branch type in signal contexts.
 * XNU's general Mach thread-state setter intentionally copies NZCV only.
 * Use XNU's authenticated saved-state helper for these additional user bits,
 * preserving all native privileged/control bits and the EL0 execution mode. */
#define RD_SIG_PSTATE_USER (PSR64_NZCV_MASK|PSR64_SSBS_64|PSR64_DIT|PSR_BTYPE_MASK)
_Static_assert(RD_SIG_PSTATE_USER==0xf1001c00U,"Linux AArch64 user PSTATE bits");
static void rd_sig_set_user_pstate(thread_t thread,uint32_t value)
{
    arm_saved_state_t *saved=get_user_regs(thread);
    uint32_t native=get_saved_state_cpsr(saved);
    set_user_saved_state_cpsr(saved,(native&~RD_SIG_PSTATE_USER)|(value&RD_SIG_PSTATE_USER));
}
static int rd_sig_linux(int native)
{
    static const uint8_t numbers[32]={0,1,2,3,4,5,6,10,8,9,30,11,31,13,14,15,
        0,20,19,17,18,21,22,16,24,25,26,27,28,23,0,12};
    for(unsigned i=1;i<32;i++)if(numbers[i]==native)return i;
    return 0;
}
static uint64_t rd_sig_linux_mask(sigset_t native)
{
    uint64_t result=0;
    for(unsigned i=1;i<NSIG;i++){int n=rd_sig_linux(i);if(n&&(native&sigmask(i)))result|=1ULL<<(n-1);}
    return result;
}
void rd_linux_signal_status(proc_t p,uint64_t *blocked,uint64_t *ignored,uint64_t *caught)
{
    sigset_t explicit_ignore=0;
    proc_lock(p);
    for(unsigned signal=1;signal<NSIG;signal++)
        if(SIGACTION(p,signal)==(user_addr_t)SIG_IGN)explicit_ignore|=sigmask(signal);
    sigset_t installed=p->p_sigcatch;
    struct uthread *leader=TAILQ_FIRST(&p->p_uthlist);
    *blocked=leader?(leader->rd_linux_mask&~rd_sig_linux_mask(~(sigset_t)0))|
        rd_sig_linux_mask(leader->uu_sigmask):0;
    proc_unlock(p);
    *ignored=rd_sig_linux_mask(explicit_ignore);
    *caught=rd_sig_linux_mask(installed);
}
static sigset_t rd_sig_native_mask(uint64_t linux)
{
    sigset_t result=0;
    for(unsigned i=1;i<NSIG;i++){int n=rd_sig_linux(i);if(n&&(linux&(1ULL<<(n-1))))result|=sigmask(i);}
    return result&~sigcantmask;
}
#include "rdxnu_linux_signal_diagnostic.h"
static void rd_sig_badframe(struct proc *p)
{
    struct uthread *ut=current_uthread();proc_lock(p);
    proc_set_sigact(p,SIGSEGV,SIG_DFL);p->p_sigignore&=~sigmask(SIGSEGV);p->p_sigcatch&=~sigmask(SIGSEGV);ut->uu_sigmask&=~sigmask(SIGSEGV);
    proc_unlock(p);psignal(p,SIGSEGV);
}
/* Called with the native signal lock held; returns with that lock held. */
static bool rd_linux_sendsig(struct proc *p,user_addr_t catcher,int native,int oldmask)
{
    if(!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX))return false;
    struct rd_linux_proc_state *side=p->p_stats->ps_rd_linux;
    thread_t thread=current_thread();struct uthread *ut=get_bsdthread_info(thread);
    int signal=rd_sig_linux(native);
    uint64_t restorer=side&&signal?side->signal_restorer[signal]:0;
    if(!restorer&&side)restorer=side->signal_trampoline;
    uint64_t flags=side&&signal?side->signal_flags[signal]:0;
    uint64_t action_mask=side&&signal?side->signal_masks[signal]:0;
    proc_unlock(p);
    struct rd_sig_frame *frame=kalloc_type(struct rd_sig_frame,Z_WAITOK|Z_ZERO);
    arm_thread_state64_t regs={};arm_neon_state64_t neon={};
    mach_msg_type_number_t count=ARM_THREAD_STATE64_COUNT;
    bool ok=frame&&signal&&restorer&&thread_getstatus(thread,ARM_THREAD_STATE64,(thread_state_t)&regs,&count)==KERN_SUCCESS;
    count=ARM_NEON_STATE64_COUNT;
    if(ok)ok=thread_getstatus(thread,ARM_NEON_STATE64,(thread_state_t)&neon,&count)==KERN_SUCCESS;
    bool alternate=(ut->uu_flag&UT_ALTSTACK)&&!(ut->uu_sigstk.ss_flags&SA_ONSTACK)&&(flags&0x08000000);
    uint64_t top=alternate?ut->uu_sigstk.ss_sp+ut->uu_sigstk.ss_size:regs.sp;
    uint64_t sp=(top-sizeof(*frame)-16)&~15ULL;
    if(ok){
        uint64_t old_linux=ut->rd_linux_saved_mask_valid?ut->rd_linux_saved_mask:ut->rd_linux_mask;
        frame->uc.mask=(old_linux&~rd_sig_linux_mask(~(sigset_t)0))|rd_sig_linux_mask((sigset_t)oldmask);
        frame->uc.stack.sp=ut->uu_sigstk.ss_sp;frame->uc.stack.size=ut->uu_sigstk.ss_size;
        frame->uc.stack.flags=(ut->uu_flag&UT_ALTSTACK)?((ut->uu_sigstk.ss_flags&SA_ONSTACK)?1:0):2;
        memcpy(frame->uc.machine.regs,regs.x,sizeof(regs.x));
        frame->uc.machine.regs[29]=regs.fp;frame->uc.machine.regs[30]=regs.lr;
        frame->uc.machine.sp=regs.sp;frame->uc.machine.pc=regs.pc;frame->uc.machine.pstate=regs.cpsr&RD_SIG_PSTATE_USER;
        struct rd_sig_fpsimd *fp=(void *)frame->uc.machine.reserved;
        fp->magic=0x46508001;fp->size=sizeof(*fp);fp->fpsr=neon.fpsr;fp->fpcr=neon.fpcr;
        memcpy(fp->vectors,neon.q,sizeof(fp->vectors));
        /* SI_USER for asynchronous delivery; fault/child payloads are added
         * as separately tested contracts rather than guessed from uu_code. */
        ((int32_t *)frame->info)[0]=signal;
        if(native==SIGSEGV||native==SIGBUS||native==SIGILL||native==SIGFPE||native==SIGTRAP){
            ((int32_t *)frame->info)[2]=1;
            *(uint64_t *)(void *)(frame->info+16)=regs.pc;
        }
        uint64_t record[2]={regs.fp,regs.lr};
        ok=sp<top&&copyout(frame,sp,sizeof(*frame))==0&&copyout(record,sp+sizeof(*frame),sizeof(record))==0;
        if(ok){
            regs.x[0]=signal;regs.x[1]=sp;regs.x[2]=sp+__builtin_offsetof(struct rd_sig_frame,uc);
            regs.sp=sp;regs.fp=sp+sizeof(*frame);regs.lr=restorer;regs.pc=catcher;
            regs.cpsr=(PSR64_USER64_DEFAULT&~RD_SIG_PSTATE_USER)|
                ((uint32_t)frame->uc.machine.pstate&~PSR_BTYPE_MASK)|(2U<<PSR_BTYPE_SHIFT);
            ok=thread_setstatus(thread,ARM_THREAD_STATE64,(thread_state_t)&regs,ARM_THREAD_STATE64_COUNT)==KERN_SUCCESS;
            if(ok)rd_sig_set_user_pstate(thread,regs.cpsr);
        }
    }
    if(!ok)rd_sig_trace_failure(p,1,EINVAL,regs.sp,regs.pc,regs.cpsr,0,0,0);
    if(frame)kfree_type(struct rd_sig_frame,frame);
    proc_lock(p);
    if(ok){if(alternate)ut->uu_sigstk.ss_flags|=SA_ONSTACK;
        ut->rd_linux_mask=((ut->rd_linux_mask|action_mask)&~rd_sig_linux_mask(~(sigset_t)0))|rd_sig_linux_mask(ut->uu_sigmask);
        ut->rd_linux_saved_mask_valid=0;}
    else {
        /* Bad user stacks/restorers terminate this Linux task, never fall
         * through to a Darwin frame which the Linux handler cannot decode. */
        proc_unlock(p);rd_sig_badframe(p);proc_lock(p);
    }
    return true;
}
int rd_linux_sigreturn(struct proc *p)
{
    thread_t thread=current_thread();arm_thread_state64_t regs={};arm_neon_state64_t neon={};
    mach_msg_type_number_t count=ARM_THREAD_STATE64_COUNT;
    if(thread_getstatus(thread,ARM_THREAD_STATE64,(thread_state_t)&regs,&count))return EINVAL;
    struct rd_sig_frame *frame=kalloc_type(struct rd_sig_frame,Z_WAITOK|Z_ZERO);
    if(!frame)return ENOMEM;
    int error=copyin(regs.sp,frame,sizeof(*frame));
    struct rd_sig_context *context=&frame->uc.machine;
    struct rd_sig_fpsimd *fp=(void *)context->reserved;
    if(!error&&((regs.sp&15)||(context->sp&15)||(context->pc&3)||
        (context->pstate&~(uint64_t)RD_SIG_PSTATE_USER)||fp->magic!=0x46508001||fp->size!=sizeof(*fp)||
        *(uint64_t *)(void *)(context->reserved+sizeof(*fp))||
        (frame->uc.stack.flags&~3U)||(!(frame->uc.stack.flags&2)&&frame->uc.stack.size<5120)))error=EINVAL;
    if(!error){
        memcpy(regs.x,context->regs,sizeof(regs.x));regs.fp=context->regs[29];regs.lr=context->regs[30];
        regs.sp=context->sp;regs.pc=context->pc;regs.cpsr=(PSR64_USER64_DEFAULT&~RD_SIG_PSTATE_USER)|(uint32_t)context->pstate;
        memcpy(neon.q,fp->vectors,sizeof(fp->vectors));neon.fpsr=fp->fpsr;neon.fpcr=fp->fpcr;
        if(thread_setstatus(thread,ARM_NEON_STATE64,(thread_state_t)&neon,ARM_NEON_STATE64_COUNT)||
           thread_setstatus(thread,ARM_THREAD_STATE64,(thread_state_t)&regs,ARM_THREAD_STATE64_COUNT))error=EINVAL;
        if(!error)rd_sig_set_user_pstate(thread,regs.cpsr);
    }
    if(!error){
        struct uthread *ut=get_bsdthread_info(thread);proc_lock(p);
        ut->uu_sigmask=rd_sig_native_mask(frame->uc.mask);ut->rd_linux_mask=frame->uc.mask&~((1ULL<<8)|(1ULL<<18));
        if(frame->uc.stack.flags&2){ut->uu_flag&=~UT_ALTSTACK;ut->uu_sigstk.ss_flags=SA_DISABLE;}
        else{ut->uu_flag|=UT_ALTSTACK;ut->uu_sigstk.ss_sp=frame->uc.stack.sp;ut->uu_sigstk.ss_size=frame->uc.stack.size;ut->uu_sigstk.ss_flags=(frame->uc.stack.flags&1)?SA_ONSTACK:0;}
        proc_unlock(p);signal_setast(thread);
    }
    if(error)rd_sig_trace_failure(p,2,error,regs.sp,context->pc,context->pstate,fp->magic,fp->size,*(uint64_t *)(void *)(context->reserved+sizeof(*fp)));
    kfree_type(struct rd_sig_frame,frame);if(error)rd_sig_badframe(p);return error;
}
