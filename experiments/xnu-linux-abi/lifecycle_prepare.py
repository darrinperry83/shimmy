"""Native parent-death signals and unchanged-systemd namespace probing."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
    root=Path(root)
    def read(relative):
        path=root/relative
        before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes())
        return path,before,data.decode()
    path,before,s=read('bsd/kern/rdxnu_linux_exec.h')
    s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'lifecycle/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
    s=replace_once(s,'    else if(nr==279||','    else if(nr==136){int error=rd_linux_pending(p,get_saved_state_reg(state,0),get_saved_state_reg(state,1));value=error?-rd_linux_errno(error):0;}\n    else if(nr==167&&(get_saved_state_reg(state,0)==1||get_saved_state_reg(state,0)==2))value=rd_linux_lifecycle(p,state);\n    else if(nr==279||')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/kern/rdxnu_linux_state.h')
    s=replace_once(s,'    uint64_t heap_base, heap_current;', '    uint64_t heap_base, heap_current;\n    uint32_t pdeath_signal;uint64_t pdeath_parent;')
    s+='\nbool rd_linux_pdeath_deliver_locked(struct proc *,struct proc *);\nvoid rd_linux_pdeath_reparent(struct proc *,struct proc *);\n'
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/kern/kern_sig.c')
    anchor='        memcpy(target->queued,old->queued,sizeof(target->queued));'
    s=replace_once(s,anchor,anchor+'''
        /* Ordinary exec retains policy. A privileged credential transition
         * must not restore policy already invalidated by native credentials. */
        if(kauth_cred_getuid(proc_ucred_unsafe(source))==kauth_cred_getuid(proc_ucred_unsafe(replacement))&&
            kauth_cred_getgid(proc_ucred_unsafe(source))==kauth_cred_getgid(proc_ucred_unsafe(replacement))){
            target->pdeath_signal=old->pdeath_signal;target->pdeath_parent=old->pdeath_parent;
        }
''')
    edits[path]=(before,s.encode()+b'\n'+(HERE/'lifecycle/native.inc').read_bytes())
    path,before,s=read('bsd/kern/kern_exit.c')
    s=replace_once(s,'\twhile ((q = p->p_children.lh_first) != NULL) {','\twhile ((q = p->p_children.lh_first) != NULL) {\n        if(rd_linux_pdeath_deliver_locked(p,q))continue;')
    s=replace_once(s,'\tchild->p_pptr = parent;\n\tchild->p_ppid = proc_getpid(parent);','\tchild->p_pptr = parent;\n\tchild->p_ppid = proc_getpid(parent);\n    rd_linux_pdeath_reparent(child,parent);')
    edits[path]=(before,s.encode())
    path,before,s=read('bsd/kern/kern_credential.c')
    s=replace_once(s,'bool\nkauth_cred_proc_update(', 'void rd_linux_pdeath_credentials(proc_t,kauth_cred_t,kauth_cred_t);\nbool\nkauth_cred_proc_update(')
    s=replace_once(s,'\t\t\tproc_update_creds_onproc(p, new_cred);','\t\t\trd_linux_pdeath_credentials(p,cur_cred,new_cred);\n\t\t\tproc_update_creds_onproc(p, new_cred);')
    edits[path]=(before,s.encode());return edits
