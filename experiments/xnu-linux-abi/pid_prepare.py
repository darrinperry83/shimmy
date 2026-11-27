"""Core PID 1 view over owned domains; procfs and full init signals are pending."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent


def overlay(root,edits):
    root=Path(root)
    path=root/'bsd/kern/rdxnu_linux_state.h';before,data=edits[path]
    text=data.decode()+'''
pid_t rd_linux_pid_public(struct proc *,pid_t);
pid_t rd_linux_pid_visible(struct proc *,struct proc *);
pid_t rd_linux_pid_parent(struct proc *);
proc_t rd_linux_pid_resolve(struct proc *,pid_t);
int rd_linux_pid_selector(struct proc *,pid_t,pid_t *,bool);
bool rd_linux_pid_signal_supported(struct proc *,int);
'''
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/kern_sig.c';before,data=edits[path];text=data.decode()
    text=replace_once(text,'if(signal==SIGCHLD){m->pid=p->si_pid;',
                      'if(signal==SIGCHLD){m->pid=rd_linux_pid_public(p,p->si_pid);')
    text=replace_once(text,'}else{m->pid=proc_getpid(current_proc());',
                      '}else{m->pid=rd_linux_pid_visible(p,current_proc());')
    text=replace_once(text,'        if(rd_linux_domain_id(p))return EBUSY;', '''        if(rd_linux_domain_id(p))return EBUSY;
        if(proc_getpid(p)<=1||proc_sessionid(p)!=proc_getpid(p)||p->p_pgrpid!=proc_getpid(p))return EINVAL;
        proc_list_lock();bool empty=LIST_EMPTY(&p->p_children);proc_list_unlock();
        if(!empty)return EBUSY;''')
    text=replace_once(text,'static int\nkillpg1_callback(',
        'uint64_t rd_linux_domain_id(struct proc *);\nbool rd_linux_domain_same(struct proc *,struct proc *);\nbool rd_linux_pid_signal_supported(struct proc *,int);\nstatic int\nkillpg1_callback(')
    text=replace_once(text,'\tint signum = kargp->signum;',
        '\tint signum = kargp->signum;\n\tif(rd_linux_domain_id(kargp->curproc)&&(!rd_linux_domain_same(kargp->curproc,p)||!rd_linux_pid_signal_supported(p,signum)))return PROC_RETURNED;')
    text=replace_once(text,'.pid=proc_getpid(caller),.uid=kauth_getruid()', '.pid=rd_linux_pid_visible(target,caller),.uid=kauth_getruid()')
    text+='\n'+(HERE/'pid/native.inc').read_text();edits[path]=(before,text.encode())
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];text=data.decode()
    text=replace_once(text,'bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);',
                      (HERE/'pid/dispatch.inc').read_text()+'\nbool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);')
    text=replace_once(text,'    if(nr==23||nr==24||nr==59',
                      '    if((nr==95||nr==96||nr==129||nr==154||nr==155||nr==156||nr==157||nr==172||nr==173||nr==178||nr==220||nr==260||nr==261)&&rd_linux_domain_id(p)&&rd_linux_pid_dispatch(p,state,nr,&value)){}\n    else if(nr==23||nr==24||nr==59')
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/kern_exit.c';before,data=edits[path]
    text=replace_once(data.decode(),'out.pid=native->si_pid;',
                      'out.pid=rd_linux_pid_public(current_proc(),native->si_pid);')
    edits[path]=(before,text.encode());return edits
