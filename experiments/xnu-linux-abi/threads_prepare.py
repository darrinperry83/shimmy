"""Run Linux CLONE_THREAD on XNU's native task and thread lifecycle."""
from pathlib import Path

from elf_prepare import replace_once

HERE = Path(__file__).resolve().parent


def overlay(root, edits):
    path = root / "bsd/sys/user.h"
    before, data = edits[path]
    anchor = "\tuint64_t rd_linux_saved_mask, rd_linux_saved_mask_valid;"
    text = replace_once(data.decode(), anchor, anchor + """
	uint32_t rd_linux_tid;
	uint16_t rd_linux_thread_exit_status;
	uint8_t rd_linux_pids_charged;""")
    edits[path] = before, text.encode()

    path = root / "bsd/kern/kern_fork.c"
    before, data = edits[path]
    anchor = "uthread_cleanup(uthread_t uth, thread_ro_t tro)\n{\n\ttask_t task = tro->tro_task;\n\tproc_t p    = tro->tro_proc;"
    text = replace_once(data.decode(), anchor, anchor + """
	if (p && os_atomic_xchg(&uth->rd_linux_pids_charged, 0, acq_rel)) {
		rd_cg_thread_uncharge(p);
	}""")
    edits[path] = before, text.encode()

    path = root / "bsd/kern/rdxnu_linux_exec.h"
    before, data = edits[path]
    anchor = "bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);"
    text = replace_once(data.decode(), anchor, (HERE / "threads/native.inc").read_text() + "\n" + anchor)
    anchor = "    else if((nr==95||nr==96||nr==129"
    text = replace_once(text, anchor,
        "    else if(rd_linux_thread_dispatch(p,state,nr,&value)){}\n"
        "    else if((nr==95||nr==96||nr==129")
    start = text.index("        uint32_t cleared = 0;\n        user_addr_t clear_tid")
    end = text.index("        struct exit_args args = {};", start)
    text = text[:start] + text[end:]
    edits[path] = before, text.encode()

    path = root / "bsd/kern/kern_exit.c"
    before, data = edits[path]
    text = replace_once(data.decode(), "\t\tproc_prepareexit(p, 0, TRUE);", """
		int status = uth->rd_linux_thread_exit_status;
		proc_prepareexit(p, status ? W_EXITCODE(status - 1, 0) : 0, TRUE);""".lstrip("\n"))
    text = replace_once(text, "\t\tp->p_lflag |= P_LEXIT;\n\t\tproc_transend(p, 1);", """
		p->p_lflag |= P_LEXIT;
		if (uth->rd_linux_thread_exit_status) {
			p->p_xstat = W_EXITCODE(uth->rd_linux_thread_exit_status - 1, 0);
		}
		proc_transend(p, 1);""".lstrip("\n"))
    edits[path] = before, text.encode()

    path = root / "bsd/kern/rdxnu_linux_machine.inc"
    before, data = edits[path]
    text = replace_once(data.decode(), "    ut->rd_linux_enabled = linux;",
        """    ut->rd_linux_tid = 0;
    ut->rd_linux_thread_exit_status = 0;
    ut->rd_linux_enabled = linux;""")
    edits[path] = before, text.encode()
    return edits
