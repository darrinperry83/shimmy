"""Native Unix datagram socket ABI and send-time credential attachment."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 root=Path(root)
 def read(relative):
  p=root/relative;before,data=edits[p] if p in edits else (p.read_bytes(),p.read_bytes());return p,before,data.decode()
 p,before,s=read('bsd/kern/rdxnu_linux_exec.h')
 s=replace_once(s,'    case ENOTSUP: return 95;', '''    case ENOTSOCK: return 88; case EDESTADDRREQ: return 89; case EMSGSIZE: return 90;
    case EPROTOTYPE: return 91; case ENOPROTOOPT: return 92; case EPROTONOSUPPORT: return 93;
    case ESOCKTNOSUPPORT: return 94; case EAFNOSUPPORT: return 97; case EADDRINUSE: return 98;
    case EADDRNOTAVAIL: return 99; case ENETDOWN: return 100; case ENETUNREACH: return 101;
    case ENETRESET: return 102; case ECONNABORTED: return 103; case ECONNRESET: return 104;
    case ENOBUFS: return 105; case EISCONN: return 106; case ENOTCONN: return 107;
    case ESHUTDOWN: return 108; case ETOOMANYREFS: return 109; case ETIMEDOUT: return 110;
    case ECONNREFUSED: return 111; case EHOSTDOWN: return 112; case EHOSTUNREACH: return 113;
    case EALREADY: return 114; case EINPROGRESS: return 115;
    case ENOTSUP: return 95;''')
 s=replace_once(s,'static int64_t rd_linux_memory(', (HERE/'sockets/dispatch.inc').read_text()+'\nstatic int64_t rd_linux_memory(')
 s=replace_once(s,'    else if(nr==136)', '    else if(nr>=198&&nr<=212)value=rd_linux_socket_dispatch(p,state,nr);\n    else if(nr==136)')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/kern/uipc_syscalls.c');edits[p]=(before,s.encode()+b'\n'+(HERE/'sockets/native.inc').read_bytes())
 p,before,s=read('bsd/kern/uipc_usrreq.c')
 s=replace_once(s,'static int\nuipc_send(', 'bool rd_linux_socket_peer_reset(struct socket *,int);\nint rd_linux_socket_credentials(struct socket *,proc_t,struct mbuf **);\nstatic int\nuipc_send(')
 anchor='\t\tif (sbappendaddr(&so2->so_rcv, from, m, control, &error)) {'
 s=replace_once(s,anchor,'''        error=rd_linux_socket_credentials(so2,p,&control);
        if(error){if(so!=so2)socket_unlock(so2,1);if(nam)unp_disconnect(unp);break;}
'''+anchor)
 s=replace_once(s,'\tso->so_error = (u_short)errno;', '\tif(!rd_linux_socket_peer_reset(so,errno))so->so_error = (u_short)errno;')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/kern/kern_event.c')
 s=replace_once(s,'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY)error=ENOTSUP;', 'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_SOCKET)error=ENOTSUP;')
 edits[p]=(before,s.encode());return edits
