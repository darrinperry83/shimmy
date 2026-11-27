"""Current Linux thread signals through XNU psignal_uthread, with SI_TKILL."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 root=Path(root);path=root/'bsd/kern/kern_sig.c';before,data=edits[path];s=data.decode()
 s=replace_once(s,'extern void rd_linux_signal_post(struct proc *,int,bool);','extern void rd_linux_signal_post(struct proc *,int,bool,bool);')
 s=replace_once(s,'rd_linux_signal_post(sig_proc,signum,rd_already_pending);','rd_linux_signal_post(sig_proc,signum,rd_already_pending,(flavor&PSIG_THREAD)!=0);')
 s=replace_once(s,'void rd_linux_signal_post(struct proc *p,int signal,bool already)','void rd_linux_signal_post(struct proc *p,int signal,bool already,bool threaded)')
 s=replace_once(s,'m->code=0;m->status=0;','m->code=threaded?-6:0;m->status=0;')
 edits[path]=(before,s.encode()+b'\n'+(HERE/'selfsignal/native.inc').read_bytes())
 path=root/'bsd/dev/arm/unix_signal.c';before,data=edits[path];s=data.decode()
 # sendsig is earlier than signalfd's private lock/helpers, so declare only the
 # small metadata accessor there; its implementation follows native helpers.
 s=replace_once(s,'static bool rd_linux_sendsig(', 'void rd_linux_signal_consume_info(proc_t,unsigned,struct rd_signal_meta *);\nstatic bool rd_linux_sendsig(')
 s=replace_once(s,'    proc_unlock(p);\n    struct rd_sig_frame *frame=', '    struct rd_signal_meta info={};rd_linux_signal_consume_info(p,(unsigned)signal,&info);\n    proc_unlock(p);\n    struct rd_sig_frame *frame=')
 s=replace_once(s,'        ((int32_t *)frame->info)[0]=signal;', '''        ((int32_t *)frame->info)[0]=signal;
        if(native!=SIGCHLD){((int32_t *)frame->info)[2]=info.code;
            ((uint32_t *)frame->info)[4]=info.pid;((uint32_t *)frame->info)[5]=info.uid;}''')
 edits[path]=(before,s.encode())
 path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];s=data.decode()
 s=replace_once(s,'static int64_t rd_linux_memory(', 'int rd_linux_self_tgkill(struct proc *,int,int,int);\nstatic int64_t rd_linux_memory(')
 s=replace_once(s,'    else if(nr==136)', '''    else if(nr==131){int error=rd_linux_self_tgkill(p,(int)get_saved_state_reg(state,0),(int)get_saved_state_reg(state,1),(int)get_saved_state_reg(state,2));value=error?-rd_linux_errno(error):0;}
    else if(nr==136)''')
 edits[path]=(before,s.encode());return edits
