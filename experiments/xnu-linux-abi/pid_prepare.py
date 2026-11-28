"""PID namespace views over native XNU process identity and lifetime."""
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
struct rd_pidns;
int rd_linux_unshare(proc_t,uint64_t);
void rd_pidns_publish(proc_t);
int rd_pidns_fork_error(proc_t);
struct rd_pidns *rd_pidns_hold(proc_t);
void rd_pidns_release(struct rd_pidns *);
bool rd_pidns_same(proc_t,proc_t);
bool rd_pidns_init(proc_t);
pid_t rd_pidns_init_native(proc_t);
pid_t rd_pidns_project(struct rd_linux_domain *,struct rd_pidns *,proc_t);
pid_t rd_pidns_number(struct rd_linux_domain *,struct rd_pidns *,pid_t);
pid_t rd_pidns_parent_in_view(struct rd_linux_domain *,struct rd_pidns *,proc_t);
proc_t rd_pidns_resolve(struct rd_linux_domain *,struct rd_pidns *,pid_t);
'''
    edits[path]=(before,text.encode())
    edits[root/'bsd/kern/rdxnu_linux_pidns.inc']=(None,(HERE/'pid/namespace.inc').read_bytes())
    path=root/'bsd/kern/kern_sig.c';before,data=edits[path];text=data.decode()
    text=replace_once(text,'}else{m->pid=proc_getpid(current_proc());',
                      '}else{m->pid=rd_linux_pid_visible(p,current_proc());')
    text=replace_once(text,'        if(rd_linux_domain_id(p))return EBUSY;', '''        if(rd_linux_domain_id(p))return EBUSY;
        if(proc_getpid(p)<=1||proc_sessionid(p)!=proc_getpid(p)||p->p_pgrpid!=proc_getpid(p))return EINVAL;
        proc_list_lock();bool empty=LIST_EMPTY(&p->p_children);proc_list_unlock();
        if(!empty)return EBUSY;''')
    text=replace_once(text,'static int\nkillpg1_callback(',
        'uint64_t rd_linux_domain_id(struct proc *);\npid_t rd_linux_pid_visible(struct proc *,struct proc *);\nbool rd_linux_pid_signal_supported(struct proc *,int);\nstatic int\nkillpg1_callback(')
    text=replace_once(text,'\tint signum = kargp->signum;',
        '\tint signum = kargp->signum;\n\tif(rd_linux_domain_id(kargp->curproc)&&(!rd_linux_pid_visible(kargp->curproc,p)||!rd_linux_pid_signal_supported(p,signum)))return PROC_RETURNED;')
    text=replace_once(text,'.pid=proc_getpid(caller),.uid=kauth_getruid()', '.pid=rd_linux_pid_visible(target,caller),.uid=kauth_getruid()')
    text+='\n'+(HERE/'pid/native.inc').read_text();edits[path]=(before,text.encode())
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path];text=data.decode()
    text=replace_once(text,'bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);',
                      (HERE/'pid/dispatch.inc').read_text()+'\nbool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);')
    text=replace_once(text,'    if(nr==23||nr==24||nr==59',
                      '    if((nr==95||nr==96||nr==129||nr==154||nr==155||nr==156||nr==157||nr==172||nr==173||nr==178||nr==220||nr==260||nr==261)&&rd_linux_domain_id(p)&&rd_linux_pid_dispatch(p,state,nr,&value)){}\n    else if(nr==97){int error=rd_linux_unshare(p,get_saved_state_reg(state,0));value=error?-rd_linux_errno(error):0;}\n    else if(nr==23||nr==24||nr==59')
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/kern_exit.c';before,data=edits[path]
    text=replace_once(data.decode(),'out.pid=native->si_pid;',
                      'out.pid=rd_linux_pid_public(current_proc(),native->si_pid);')
    text=replace_once(text,'    }\n    return PROC_NULL;\n}\n\nstatic bool\nrd_linux_subreaper_adopt_locked',
        """    }
    pid_t namespace_init = rd_pidns_init_native(exiting);
    if (namespace_init && namespace_init != proc_getpid(exiting)) {
        proc_t adopter = proc_find_locked(namespace_init);
        if (adopter && rd_pidns_same(exiting, adopter) && !(adopter->p_lflag & P_LEXIT))
            return adopter;
        if (adopter)
            proc_rele(adopter);
    }
    return PROC_NULL;
}

static bool
rd_linux_subreaper_adopt_locked""")
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/kern_fork.c';before,data=edits[path]
    text=replace_once(data.decode(),'\t/* make child visible */\n\tpinsertchild',
        '\tif(!in_exec)rd_pidns_publish(child_proc);\n\t/* make child visible */\n\tpinsertchild')
    edits[path]=(before,text.encode())
    return edits
