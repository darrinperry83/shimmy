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
 s=replace_once(s,'    else if(nr==136)', '    else if(((nr>=198&&nr<=212)||nr==242))value=rd_linux_socket_dispatch(p,state,nr);\n    else if(nr==136)')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/kern/uipc_syscalls.c')
 s=replace_once(s,'int\naccept_nocancel(proc_ref_t p, struct accept_nocancel_args *uap,\n    int32_ref_t retval)', 'static int\nrd_accept_native(proc_ref_t p, struct accept_nocancel_args *uap,\n    int32_ref_t retval,bool rd_linux,uint32_t rd_linux_flags)')
 start=s.index('static int\nrd_accept_native(');end=s.index('\nint\naccept(proc_ref_t',start)
 accept=s[start:end]
 accept=replace_once(accept,'\tfp_set_data(fp, so);', '''\tfp_set_data(fp, so);
    if(rd_linux){
        error=rd_sock_adopt(fp,rd_linux_flags);
        if(error){fp_free(p,newfd,fp);socket_lock(so,1);so->so_state&=~SS_NOFDREF;socket_unlock(so,1);soclose(so);sodereference(head);goto out;}
    }''')
 accept=replace_once(accept,'\tif (sa == NULL) {', '''    if(rd_linux){if(uap->name)error=rd_sock_name(sa,uap->name,uap->anamelen);else error=0;if(sa)free_sockaddr(sa);goto releasefd;}
\tif (sa == NULL) {''')
 accept=replace_once(accept,'\tproc_fdlock(p);\n\tprocfdtbl_releasefd(p, newfd, NULL);', '''    if(rd_linux&&error){(void)fp->fp_glob->fg_ops->fo_close(fp->fp_glob,vfs_context_current());fp_free(p,newfd,fp);goto out;}
\tproc_fdlock(p);
\tprocfdtbl_releasefd(p, newfd, NULL);''')
 s=s[:start]+accept+'''
int accept_nocancel(proc_ref_t p,struct accept_nocancel_args *uap,int32_ref_t result)
{return rd_accept_native(p,uap,result,false,0);}
'''+s[end:]
 s=replace_once(s,'static int\nrd_accept_native(', 'static int rd_sock_adopt(struct fileproc *,uint32_t);\nstatic int rd_sock_name(struct sockaddr *,user_addr_t,user_addr_t);\nstatic int\nrd_accept_native(')
 native=(HERE/'sockets/native.inc').read_text().replace('struct rd_sock_iov {',(HERE/'sockets/stream.inc').read_text()+'\nstruct rd_sock_iov {')
 native=native.replace('static int rd_sock_receive(', (HERE/'sockets/rights.inc').read_text()+'\nstatic int rd_sock_receive(')
 edits[p]=(before,(s+'\n'+native).encode())
 p,before,s=read('bsd/kern/uipc_usrreq.c')
 s=replace_once(s,'static int\nuipc_send(', 'int rd_linux_socket_listen_cred(struct socket *,proc_t);\nint rd_linux_socket_stream_connect(struct socket *,struct socket *,struct socket *,proc_t);\nvoid rd_linux_socket_pending_detach(struct socket *);\nbool rd_linux_socket_peer_reset(struct socket *,int);\nint rd_linux_socket_credentials(struct socket *,proc_t,struct mbuf **);\nstatic int\nuipc_send(')
 anchor='\t\tif (sbappendaddr(&so2->so_rcv, from, m, control, &error)) {'
 s=replace_once(s,anchor,'''        error=rd_linux_socket_credentials(so2,p,&control);
        if(error){if(so!=so2)socket_unlock(so2,1);if(nam)unp_disconnect(unp);break;}
'''+anchor)
 s=replace_once(s,'\tso->so_error = (u_short)errno;', '\tif(!rd_linux_socket_peer_reset(so,errno))so->so_error = (u_short)errno;')
 s=replace_once(s,'static int\nunp_listen(', 'int rd_linux_socket_listen_cred(struct socket *,proc_t);\nint rd_linux_socket_stream_connect(struct socket *,struct socket *,struct socket *,proc_t);\nvoid rd_linux_socket_pending_detach(struct socket *);\nstatic int\nunp_listen(')
 s=replace_once(s,'\tunp->unp_flags |= UNP_HAVEPCCACHED;\n\treturn 0;', '\tunp->unp_flags |= UNP_HAVEPCCACHED;\n\treturn rd_linux_socket_listen_cred(unp->unp_socket,p);')
 s=replace_once(s,'\tint so_locked = 1;', '\trd_linux_socket_pending_detach(unp->unp_socket);\n\tint so_locked = 1;')
 s=replace_once(s,'\t\t/* Hold the reference on listening socket until the end */', '''        error=rd_linux_socket_stream_connect(so,so2,so3,p);
        if(error){
            /* sonewconn owns one reference and queued an attached PCB.
             * sofreelastref alone neither detaches that PCB nor unlocks it.
             * Abort removes the incomplete queue entry; the final unlock
             * releases the creation reference through native unp teardown. */
            socket_unlock(so2,1);socket_lock(so3,0);
            (void)soabort(so3);socket_unlock(so3,1);goto out;
        }
\t\t/* Hold the reference on listening socket until the end */''')
 s=replace_once(s,'int\nunp_externalize(', 'bool rd_linux_socket_recv_cloexec(void);\nint\nunp_externalize(')
 s=replace_once(s,'\t\tfp->fp_glob = rp[i];', '\t\tfp->fp_glob = rp[i];\n\t\tif(rd_linux_socket_recv_cloexec())fp->fp_flags|=FP_CLOEXEC;')
 edits[p]=(before,s.encode())
 p,before,s=read('bsd/kern/kern_event.c')
 s=replace_once(s,'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY)error=ENOTSUP;', 'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_INOTIFY&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_SOCKET)error=ENOTSUP;')
 edits[p]=(before,s.encode());return edits
