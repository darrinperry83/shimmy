"""Apply Linux capabilities at the relevant native Internet socket checks."""
from elf_prepare import replace_once


def overlay(root, edits):
    def read(relative):
        path = root / relative
        before, data = edits[path] if path in edits else (path.read_bytes(), path.read_bytes())
        return path, before, data.decode()

    for relative in ("netinet/in_pcb.c", "netinet6/in6_pcb.c"):
        path, before, source = read("bsd/" + relative)
        anchor = """				error = priv_check_cred(cred,
				    PRIV_NETINET_RESERVEDPORT, 0);"""
        source = replace_once(source, anchor, """				extern bool rd_linux_cap_authorize(kauth_cred_t, unsigned);
				if (p == current_proc() &&
				    (os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_LINUX)) {
					error = rd_linux_cap_authorize(cred, RDXNU_CAP_NET_BIND_SERVICE) ? 0 : EACCES;
				} else {
""" + anchor + """
				}""")
        edits[path] = before, source.encode()

    for relative, attach, check, replacement in (
        ("netinet/raw_ip.c", "rip_attach", "if ((so->so_state & SS_PRIV) == 0) {\n\t\treturn EPERM;",
         "if (linux ? !rd_linux_cap_authorize(so->so_cred, RDXNU_CAP_NET_RAW) :\n"
         "	    (so->so_state & SS_PRIV) == 0) {\n\t\treturn EPERM;"),
        ("netinet6/raw_ip6.c", "rip6_attach", "if ((error = proc_suser(p)) != 0) {\n\t\treturn error;",
         "error = linux ? (rd_linux_cap_authorize(so->so_cred, RDXNU_CAP_NET_RAW) ? 0 : EPERM) : proc_suser(p);\n"
         "	if (error) {\n\t\treturn error;"),
    ):
        path, before, source = read("bsd/" + relative)
        start = source.index("static int\n" + attach + "(")
        end = source.index("\nstatic ", start + 1)
        native = source[start:end]
        native = replace_once(native, "\t" + check, """	extern bool rd_linux_cap_authorize(kauth_cred_t, unsigned);
	bool linux = p == current_proc() && p != PROC_NULL &&
	    (os_atomic_load(&p->p_ladvflag, acquire) & P_RDXNU_LINUX);
	""" + replacement)
        edits[path] = before, (source[:start] + native + source[end:]).encode()
    return edits
