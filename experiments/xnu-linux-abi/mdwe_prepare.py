"""Enforce Linux MDWE using the native XNU VM range transaction."""
from elf_prepare import replace_once


def overlay(root, edits):
    def edit(relative, replacements):
        path = root / relative
        if path in edits:
            before, data = edits[path]
        else:
            before = data = path.read_bytes()
        text = data.decode()
        for old, new in replacements:
            text = replace_once(text, old, new)
        edits[path] = before, text.encode()

    edit('bsd/kern/rdxnu_linux_exec.h', [
        ('    if (nr == 167 && a0 == 38)', '''    if (nr == 167 && (a0 == 65 || a0 == 66)) { /* PR_SET/GET_MDWE */
        if (a2 | a3 | get_saved_state_reg(state, 4)) return -22;
        if (a0 == 66) return a1 ? -22 : (int64_t)rd_linux_mdwe(p);
        if (a1 != 0 && a1 != RD_MDWE_REFUSE_EXEC_GAIN &&
            a1 != (RD_MDWE_REFUSE_EXEC_GAIN | RD_MDWE_NO_INHERIT)) return -22;
        struct rd_linux_proc_state *policy = p->p_stats->ps_rd_linux;
        if (!policy) return -22;
        unsigned previous;
        if (os_atomic_cmpxchgv(&policy->mm->mdwe, 0, (unsigned)a1, &previous, acq_rel)) return 0;
        return previous == a1 ? 0 : -1;
    }
    if (nr == 167 && a0 == 38)'''),
        ('static int64_t rd_linux_memory(',
         'static unsigned rd_linux_mdwe(struct proc *);\n'
         'int rd_linux_user_mprotect(proc_t, struct mprotect_args *, bool);\n'
         'static int64_t rd_linux_memory('),
        ('        int error = mmap(p,&args,&mapped);',
         '''        if ((prot & (PROT_WRITE | PROT_EXEC)) == (PROT_WRITE | PROT_EXEC) &&
            rd_linux_mdwe(p)) return -13;
        int error = mmap(p,&args,&mapped);'''),
        ('        int error = mprotect(p,&args,&unused);',
         '''        bool mdwe = rd_linux_mdwe(p) != 0;
        int error = rd_linux_user_mprotect(p, &args, mdwe);'''),
    ])

    # Linux syscalls may not carry a sticky policy into an unrestricted
    # Darwin syscall table. The native loader and signal trampoline still
    # use their original kernel-controlled mapping and protection paths.
    edit('bsd/kern/kern_exec.c', [
        ('/* A restricted Linux task cannot acquire Mach-O entitlements. */\n'
         '\tif (!rd_linux && (os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_NO_NEW_PRIVS)) {',
         '''/* A Mach-O image cannot inherit Linux exec restrictions. */
\tif (!rd_linux && ((os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_NO_NEW_PRIVS) ||
\t    rd_linux_mdwe_inherit(p))) {'''),
    ])

    edit('bsd/kern/kern_mman.c', [
        ('int\nmprotect(__unused proc_t p, struct mprotect_args *uap, __unused int32_t *retval)',
         '''int rd_linux_user_mprotect(proc_t, struct mprotect_args *, bool);
kern_return_t rd_vm_map_protect_mdwe(vm_map_t, vm_map_offset_t, vm_map_offset_t, vm_prot_t);

int
mprotect(proc_t p, struct mprotect_args *uap, __unused int32_t *retval)
{
    return rd_linux_user_mprotect(p, uap, false);
}

int
rd_linux_user_mprotect(__unused proc_t p, struct mprotect_args *uap, bool mdwe)'''),
        ('\tresult = mach_vm_protect(user_map, user_addr, user_size,\n\t    false, prot);',
         '''\tif (mdwe && (prot & VM_PROT_EXECUTE) && user_size) {
\t\tresult = rd_vm_map_protect_mdwe(user_map, user_addr, user_end_aligned, prot);
\t} else {
\t\tresult = mach_vm_protect(user_map, user_addr, user_size, false, prot);
\t}'''),
    ])

    edit('osfmk/vm/vm_map.c', [
        ('kern_return_t\nvm_map_protect(\n',
         'static kern_return_t\nvm_map_protect_impl(\n'),
        ('\tvm_prot_ut              new_prot_u)\n{\n\tvm_map_entry_t                  entry;',
         '\tvm_prot_ut              new_prot_u,\n'
         '\tbool                    refuse_exec_gain)\n{\n\tvm_map_entry_t                  entry;'),
        ('\tvm_map_lock_ctx_set_preflight(ctx, ^kern_return_t (vm_map_lock_ctx_t vctx, vm_map_entry_t vme) {\n'
         '\t\treturn vm_map_protect_preflight(vctx, vme, set_max, &new_prot /*in/out*/);',
         '''\tbool write_requested = (new_prot & VM_PROT_WRITE) != 0;
\tvm_map_lock_ctx_set_preflight(ctx, ^kern_return_t (vm_map_lock_ctx_t vctx, vm_map_entry_t vme) {
\t\t/* Evaluate the current VM entry under the same range lock that
\t\t * commits the protection change. This includes each entry of
\t\t * a mixed-protection range before any entry is changed. */
\t\tif (refuse_exec_gain && (write_requested ||
\t\t    !(vme->protection & VM_PROT_EXECUTE))) {
\t\t\treturn KERN_PROTECTION_FAILURE;
\t\t}
\t\treturn vm_map_protect_preflight(vctx, vme, set_max, &new_prot /*in/out*/);'''),
    ])
    path = root / 'osfmk/vm/vm_map.c'
    before, data = edits[path]
    wrappers = '''
kern_return_t
vm_map_protect(vm_map_t map, vm_map_offset_ut start, vm_map_offset_ut end,
    boolean_t set_max, vm_prot_ut prot)
{
    return vm_map_protect_impl(map, start, end, set_max, prot, false);
}

kern_return_t rd_vm_map_protect_mdwe(vm_map_t, vm_map_offset_t, vm_map_offset_t, vm_prot_t);

kern_return_t
rd_vm_map_protect_mdwe(vm_map_t map, vm_map_offset_t start, vm_map_offset_t end,
    vm_prot_t prot)
{
    return vm_map_protect_impl(map, vm_sanitize_wrap_addr(start), vm_sanitize_wrap_addr(end),
        false, vm_sanitize_wrap_prot(prot), true);
}
'''
    start = data.index(b'\nvm_map_protect_impl(')
    end = data.index(b'\n}', start) + len(b'\n}')
    edits[path] = before, data[:end] + wrappers.encode() + data[end:]
    return edits
