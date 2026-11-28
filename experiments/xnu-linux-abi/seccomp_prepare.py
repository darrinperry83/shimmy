"""Attach verified Linux filters to native syscall and thread lifetimes."""
from pathlib import Path

from elf_prepare import replace_once

HERE = Path(__file__).resolve().parent / "seccomp"


def overlay(root, edits):
    path = root / "bsd/sys/user.h"
    before, data = edits[path]
    anchor = "\tuint16_t rd_linux_thread_exit_status;"
    text = replace_once(data.decode(), anchor, anchor + """
	uint16_t rd_linux_seccomp_signal;
	struct rd_seccomp_filter *rd_linux_seccomp;""")
    edits[path] = before, text.encode()

    path = root / "bsd/kern/rdxnu_linux_state.h"
    before, data = edits[path]
    edits[path] = before, data + b"""
void rd_seccomp_inherit(struct uthread *, struct uthread *);
void rd_seccomp_cleanup(struct uthread *);
"""

    path = root / "bsd/kern/rdxnu_linux_exec.h"
    before, data = edits[path]
    text = data.decode()
    anchor = "bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);"
    text = replace_once(text, anchor, (HERE / "filter.inc").read_text() + "\n" +
                        (HERE / "native.inc").read_text() + "\n" + anchor)
    text = replace_once(text,
        "        !is_saved_state64(state)) return false;",
        """        !is_saved_state64(state)) return false;
    if (current_uthread()->rd_linux_seccomp && (get_saved_state_esr(state) & 0xffff)) {
        /* Filtered Linux threads cannot dispatch through an alternate SVC ABI. */
        set_saved_state_reg(state, 0, (uint64_t)-38);
        return true;
    }""")
    anchor = "    uint64_t nr = get_saved_state_reg(state, 8);"
    text = replace_once(text, anchor, anchor + """
    if (rd_seccomp_check(p, state, nr)) return true;""")
    anchor = "    else if(nr==136)"
    text = replace_once(text, anchor, """    else if (nr == 277) value = rd_seccomp_syscall(p, state);
    else if (nr == 92) {
        /* AArch64 implements PER_LINUX only, including the 32-bit query sentinel. */
        uint32_t personality = (uint32_t)get_saved_state_reg(state, 0);
        value = personality == 0 || personality == UINT32_MAX ? 0 : -95;
    }
    else if (nr == 167 && get_saved_state_reg(state, 0) == 21)
        value = current_uthread()->rd_linux_seccomp ? 2 : 0;
    else if (nr == 167 && get_saved_state_reg(state, 0) == 22)
        value = get_saved_state_reg(state, 1) == 2 ?
            rd_seccomp_install(p, 0, get_saved_state_reg(state, 2)) : -22;
""" + anchor)
    text = replace_once(text, "case 242: case 260: case 269: case 276:", "case 242: case 260: case 269: case 276: case 277:")
    text = replace_once(text, "(first>=23&&first<=24)", "(first>=21&&first<=24)")
    anchor = "    rd_linux_machine_exec(thread,linux,mask);"
    text = replace_once(text, anchor, """    if (linux) rd_seccomp_inherit(current_uthread(), get_bsdthread_info(thread));
""" + anchor)
    anchor = "    target->rd_linux_tls=source->rd_linux_tls;"
    text = replace_once(text, anchor, """    rd_seccomp_inherit(source, target);
""" + anchor)
    anchor = "            if (thread_resume(thread) == KERN_SUCCESS) {"
    text = replace_once(text, anchor, """            rd_seccomp_inherit(parent, child);
""" + anchor)
    edits[path] = before, text.encode()

    path = root / "bsd/kern/kern_fork.c"
    before, data = edits[path]
    text = replace_once(data.decode(),
        "uthread_destroy(uthread_t uth)\n{\n\tuthread_destroy_proc_refcount(uth);",
        """uthread_destroy(uthread_t uth)
{
	rd_seccomp_cleanup(uth);
	uthread_destroy_proc_refcount(uth);""")
    edits[path] = before, text.encode()

    path = root / "bsd/kern/kern_exit.c"
    before, data = edits[path]
    text = replace_once(data.decode(), "if (uth->rd_linux_thread_exit_status) {",
        """if (uth->rd_linux_seccomp_signal) {
			p->p_xstat = W_EXITCODE(0, uth->rd_linux_seccomp_signal);
		} else if (uth->rd_linux_thread_exit_status) {""")
    text = replace_once(text, "proc_prepareexit(p, status ? W_EXITCODE(status - 1, 0) : 0, TRUE);",
        """proc_prepareexit(p, uth->rd_linux_seccomp_signal ?
		    W_EXITCODE(0, uth->rd_linux_seccomp_signal) :
		    status ? W_EXITCODE(status - 1, 0) : 0, TRUE);""")
    edits[path] = before, text.encode()

    path = root / "bsd/kern/kern_sig.c"
    before, data = edits[path]
    edits[path] = before, data + b"""
extern uint64_t rd_linux_seccomp_live;
SYSCTL_QUAD(_kern, OID_AUTO, rdxnu_seccomp_live, CTLFLAG_RD | CTLFLAG_LOCKED,
    &rd_linux_seccomp_live, "Live Linux syscall filters");
"""
    return edits
