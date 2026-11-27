"""Service setup over native limits and credentials; independent Linux group view."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent
def overlay(root,edits):
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path]
    text=replace_once(data.decode(),'bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);',
        (HERE/'service_setup/dispatch.inc').read_text()+'\nbool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);')
    text=replace_once(text,'    if(nr==81||nr==436)',
        '    if(nr==158||nr==159)value=rd_linux_service_setup(p,state,nr);\n    else if(nr==144||nr==146)value=rd_linux_identity(p,state,nr);\n    else if(nr==81||nr==436)')
    # Group state belongs to the task credential, survives exec and is copied
    # at fork. It is separate from shared-map bookkeeping and signal actions.
    text=replace_once(text,'    s->signal_trampoline=old->signal_trampoline;',
        '    s->groups_valid=old->groups_valid;s->group_count=old->group_count;\n    memcpy(s->groups,old->groups,sizeof(s->groups));\n    s->signal_trampoline=old->signal_trampoline;')
    text=replace_once(text,'    rd_linux_state_free(p);\n    uint64_t mask=0;',
        '''    uint32_t groups[16]={};unsigned group_count=0;bool groups_valid=false;
    struct rd_linux_proc_state *old=p->p_stats->ps_rd_linux;
    if(linux&&old){lck_mtx_lock(&old->heap_lock);groups_valid=old->groups_valid;
        group_count=old->group_count;memcpy(groups,old->groups,sizeof(groups));lck_mtx_unlock(&old->heap_lock);}
    rd_linux_state_free(p);
    uint64_t mask=0;''')
    text=replace_once(text,'        s->mm->base = s->mm->current = base;',
        '        s->groups_valid=groups_valid;s->group_count=group_count;memcpy(s->groups,groups,sizeof(groups));\n        s->mm->base = s->mm->current = base;')
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/rdxnu_linux_state.h';before,data=edits[path]
    text=replace_once(data.decode(),'    struct rd_linux_mm_state *mm;',
        '    struct rd_linux_mm_state *mm;\n    uint32_t groups[16],group_count;\n    bool groups_valid;')
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/kern_prot.c';before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes())
    edits[path]=(before,data+b'\n'+(HERE/'service_setup/groups.inc').read_bytes())
    path=root/'bsd/kern/kern_resource.c';before,data=edits[path]
    text=replace_once(data.decode(),'#include <sys/resourcevar.h>',
        '#include <sys/resourcevar.h>\n#include <kern/rdxnu_linux_state.h>')
    text=replace_once(text,'\t\tvm_map_set_user_wire_limit(current_map(), (vm_size_t)newrlim->rlim_cur);',
        '''        /* A Linux shared-map spawn child owns private process limits,
         * but still borrows its parent's map until exec. The native exec path
         * installs its limit on the new map. Never change the parent's quota. */
        if(!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX) ||
            !rd_linux_vfork_borrowed(current_task()))
            vm_map_set_user_wire_limit(current_map(), (vm_size_t)newrlim->rlim_cur);''')
    edits[path]=(before,text.encode());return edits
