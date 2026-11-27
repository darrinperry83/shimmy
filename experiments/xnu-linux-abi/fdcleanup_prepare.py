"""Linux bulk descriptor cleanup and waiting filesystem writeback via XNU."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent
def overlay(root,edits):
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path]
    text=replace_once(data.decode(),'bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);',
        (HERE/'fdcleanup/dispatch.inc').read_text()+'\nbool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);')
    text=replace_once(text,'    if(nr==434||nr==424',
        '    if(nr==81||nr==436)value=rd_linux_fdcleanup(p,state,nr);\n    else if(nr==434||nr==424')
    edits[path]=(before,text.encode())
    path=root/'bsd/kern/kern_descrip.c';before,data=edits[path]
    edits[path]=(before,data+b'\n'+(HERE/'fdcleanup/native.inc').read_bytes())
    path=root/'bsd/vfs/vfs_syscalls.c';before,data=edits[path]
    text=replace_once(data.decode(),'/* ARGSUSED */\nint\nsync(__unused proc_t p,',
        '''/* Linux sync waits for filesystem writeback; Darwin sync keeps its
 * original asynchronous semantics. The native iterator retains mount refs. */
int rd_linux_sync(void)
{
    uint32_t waitfor=MNT_WAIT;
    (void)vfs_iterate(0,sync_callback,&waitfor);
    return 0;
}

/* ARGSUSED */
int
sync(__unused proc_t p,''')
    edits[path]=(before,text.encode());return edits
