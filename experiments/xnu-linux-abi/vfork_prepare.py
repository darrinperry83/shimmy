"""Private native task-map sharing; no stock struct layout changes."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 def read(relative):
  p=root/relative;before,data=edits.get(p,(p.read_bytes() if p.exists() else None,p.read_bytes() if p.exists() else b''));return p,before,data.decode()
 path,before,s=read('bsd/kern/rdxnu_linux_exec.h')
 anchor='static bool rd_linux_fork_flags('
 s=replace_once(s,anchor,(HERE/'vfork/dispatch.inc').read_text()+'\n'+anchor)
 s=replace_once(s,'return (flags&0xff)==17&&!(flags&~0x1300011ULL)&&!stack&&!tls;', 'return rd_linux_vfork_flags(flags,stack,tls)||((flags&0xff)==17&&!(flags&~0x1300011ULL)&&!stack&&!tls);')
 # Both owned PID-domain and unbound Linux clone go through one native call.
 anchor='struct fork_args args={};error=fork(p,&args,result);'
 if s.count(anchor)!=2:raise ValueError('expected both Linux clone dispatchers')
 s=s.replace(anchor,'error=rd_linux_clone(p,state,result);')
 s=replace_once(s,'    set_user_saved_state_reg(state,0,0);','''    if(rd_linux_vfork_borrowed(get_threadtask(thread))){
        struct rd_linux_proc_state *src=parent->p_stats->ps_rd_linux,*dst=child->p_stats->ps_rd_linux;
        os_ref_retain(&src->mm->refs);rd_linux_mm_release(dst->mm);dst->mm=src->mm;
        saved_state64(state)->sp=get_saved_state_reg(caller,1);
    }
    set_user_saved_state_reg(state,0,0);''')
 edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/kern_fork.c')
 s=replace_once(s,'\t\tvm_map_setup(get_task_map(child_task), child_task);','\t\tif(!rd_linux_vfork_borrowed(child_task))vm_map_setup(get_task_map(child_task), child_task);')
 edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/rdxnu_linux_state.h');s+='\nbool rd_linux_vfork_borrowed(task_t);\n';edits[path]=(before,s.encode())
 path,before,s=read('osfmk/kern/task.c')
 anchor='/* Create a task, but leave the task ports disabled */'
 s=replace_once(s,anchor,'#include "rdxnu_linux_vfork.inc"\n\n'+anchor)
 s=replace_once(s,'\t\tnew_task->map = vm_map_fork(ledger, parent_task->map, 0);','\t\tnew_task->map = rd_linux_vfork_map(parent_task,new_task);\n\t\tif(!new_task->map)new_task->map = vm_map_fork(ledger, parent_task->map, 0);')
 anchor='\tvm_map_terminate(task->map);'
 if s.count(anchor)!=2:raise ValueError('expected terminate and committed-exec map teardown')
 s=s.replace(anchor,'\tif(!rd_linux_vfork_terminate_map(task))vm_map_terminate(task->map);')
 s=replace_once(s,'\t\tassert(task->ledger == task->map->pmap->ledger);','\t\tassert(task->ledger == task->map->pmap->ledger || rd_linux_vfork_borrowed(task));')
 s=replace_once(s,'\tvm_map_deallocate(task->map);','\tvm_map_deallocate(task->map);\n\trd_linux_vfork_task_free(task);')
 edits[path]=(before,s.encode())
 path,before,s=read('osfmk/kern/ipc_tt.c')
 s=replace_once(s,'\tassert(task_is_a_corpse(task) || task->map->owning_task == task);', '\tassert(task_is_a_corpse(task) || task->map->owning_task == task || rd_linux_vfork_borrowed(task));')
 # Declare after the headers, where task_t is defined.
 s=replace_once(s,'\t/* verify vm_map_setup called */','\textern bool rd_linux_vfork_borrowed(task_t);\n\t/* verify vm_map_setup called */')
 edits[path]=(before,s.encode())
 edits[root/'osfmk/kern/rdxnu_linux_vfork.inc']=(None,(HERE/'vfork/native.inc').read_bytes())
 return edits
