"""Socket lifecycle readiness for zero-interest original sd-bus subscriptions."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 def read(relative):
  path=root/relative;before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes());return path,before,data.decode()
 path,before,text=read('bsd/sys/event_private.h')
 text=replace_once(text,'#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 26)','#define EVFILTID_RDXNU_SOCKSTATE   (EVFILT_SYSCOUNT + 26)\n#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 27)');edits[path]=(before,text.encode())
 path,before,text=read('bsd/kern/kern_event.c')
 text=replace_once(text,'extern const struct filterops rd_pidfd_filtops;','extern const struct filterops rd_pidfd_filtops;\nextern const struct filterops rd_sockstate_filtops;\nbool rd_linux_socket_domain(struct socket *,uint64_t *);')
 text=replace_once(text,'if(target->fp_glob==fp->fp_glob)error=EINVAL;','uint64_t socket_domain=0;\n    if(is_socket&&!rd_linux_socket_domain(fp_get_data(target),&socket_domain))error=ENOTSUP;\n    else if(target->fp_glob==fp->fp_glob)error=EINVAL;')
 text=replace_once(text,'\t[EVFILTID_RDXNU_PIDFD]', '\t[EVFILTID_RDXNU_SOCKSTATE]      = &rd_sockstate_filtops,\n\t[EVFILTID_RDXNU_PIDFD]');edits[path]=(before,text.encode())
 path,before,text=read('bsd/kern/uipc_socket.c');edits[path]=(before,(text+'\n'+(HERE/'sockets/state_events.inc').read_text()).encode())
 return edits
