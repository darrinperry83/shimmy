"""Stable native process handles, native readiness and identity-checked waits."""
from pathlib import Path
from elf_prepare import replace_once
HERE=Path(__file__).resolve().parent

def overlay(root,edits):
 def read(relative):
  path=root/relative;before,data=edits[path] if path in edits else (path.read_bytes(),path.read_bytes());return path,before,data.decode()
 path,before,s=read('bsd/kern/rdxnu_linux_exec.h')
 s=replace_once(s,'bool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);',(HERE/'pidfd/dispatch.inc').read_text()+'\nbool rdxnu_linux_dispatch(arm_saved_state_t *state, struct proc *p);')
 anchor='    if((nr==95||nr==96||nr==129'
 s=replace_once(s,anchor,'    if(nr==434||nr==424||(nr==95&&get_saved_state_reg(state,0)==3))value=rd_linux_pidfd_dispatch(p,state,nr);\n    else if((nr==95||nr==96||nr==129')
 edits[path]=(before,s.encode())
 path,before,s=read('bsd/sys/file_internal.h');s=replace_once(s,'DTYPE_RDXNU_INOTIFY = 16','DTYPE_RDXNU_INOTIFY = 16,\n\tDTYPE_RDXNU_PIDFD = 17');edits[path]=(before,s.encode())
 path,before,s=read('bsd/sys/event_private.h');s=replace_once(s,'#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 25)','#define EVFILTID_RDXNU_PIDFD       (EVFILT_SYSCOUNT + 25)\n#define EVFILTID_MAX               (EVFILT_SYSCOUNT + 26)\n#define RD_PIDFD_REAP_ONLY          0x1U');edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/kern_event.c');s=replace_once(s,'FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_SOCKET)error=ENOTSUP;','FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_SOCKET&&FILEGLOB_DTYPE(target->fp_glob)!=DTYPE_RDXNU_PIDFD)error=ENOTSUP;');s=replace_once(s,'extern const struct filterops rd_sigfd_filtops;','extern const struct filterops rd_sigfd_filtops;\nextern const struct filterops rd_pidfd_filtops;');s=replace_once(s,'\t[EVFILTID_RDXNU_SIGNALFD]','\t[EVFILTID_RDXNU_PIDFD]          = &rd_pidfd_filtops,\n\t[EVFILTID_RDXNU_SIGNALFD]');edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/kern_sig.c');s+='\n'+(HERE/'pidfd/native.inc').read_text();edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/rdxnu_linux_state.h');s+='\nvoid rd_linux_pidfd_notify(proc_t,long);\nint rd_linux_pidfd_stat(struct fileglob *,struct stat64 *);\nint rd_linux_pidfd_fdinfo(proc_t,int,char *,size_t);\n';edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/kern_proc.c');s=replace_once(s,'void\nproc_knote(struct proc * p, long hint)','void rd_linux_pidfd_notify(proc_t,long);\nvoid\nproc_knote(struct proc * p, long hint)');s=replace_once(s,'proc_knote(struct proc * p, long hint)\n{','proc_knote(struct proc * p, long hint)\n{\n\tif(hint&NOTE_REAP)rd_linux_pidfd_notify(p,hint);');edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/kern_exit.c')
 if s.count('p->p_stat = SZOMB;')!=2:raise ValueError('zombie publication changed')
 s=s.replace('p->p_stat = SZOMB;','p->p_stat = SZOMB;\n\t\trd_linux_pidfd_notify(p,NOTE_EXIT);')
 # Preserve every native caller; the private variant checks identity while
 # holding the native child-list/reap lock, including after every wait restart.
 anchor='int\nwaitid_nocancel(proc_t q, struct waitid_nocancel_args *uap,\n    __unused int32_t *retval)\n{'
 replacement='''int rd_linux_waitid_identity(proc_t,struct waitid_nocancel_args *,int32_t *,uint64_t);
int
waitid_nocancel(proc_t q,struct waitid_nocancel_args *uap,int32_t *retval)
{return rd_linux_waitid_identity(q,uap,retval,0);}
int
rd_linux_waitid_identity(proc_t q,struct waitid_nocancel_args *uap,
    __unused int32_t *retval,uint64_t identity)
{'''
 s=replace_once(s,anchor,replacement)
 start=s.index('rd_linux_waitid_identity(proc_t q,');tail=s[start:];tail=replace_once(tail,'\tPCHILDREN_FOREACH(q, p) {','\tPCHILDREN_FOREACH(q, p) {\n\t\tif(identity&&proc_uniqueid(p)!=identity)continue;');s=s[:start]+tail;edits[path]=(before,s.encode())
 path,before,s=read('bsd/kern/kern_descrip.c')
 s=replace_once(s,'static int\nfstat(proc_t p,','int rd_linux_pidfd_stat(struct fileglob *,struct stat64 *);\nstatic int\nfstat(proc_t p,')
 # Reuse the existing Linux stat/statx conversion, retaining native ABI output.
 anchor='\tcase DTYPE_RDXNU_EPOLL:'
 s=replace_once(s,anchor,'\tcase DTYPE_RDXNU_PIDFD:\n\t\tif(!isstat64){error=ENOTSUP;goto out;}\n\t\terror=rd_linux_pidfd_stat(fp->fp_glob,&source.sb64);break;\n'+anchor)
 s=replace_once(s,'bool match=type==DTYPE_RDXNU_EPOLL||','bool match=type==DTYPE_RDXNU_PIDFD||type==DTYPE_RDXNU_EPOLL||');edits[path]=(before,s.encode())
 path,before,s=read('bsd/vfs/vfs_syscalls.c')
 anchor='\tAUDIT_ARG(fd, uap->fd);\n\n\tif ((error = file_vnode(uap->fd, &vp))) {'
 start=s.index('fstatfs64(__unused struct proc *p,');end=s.index('\n}\n',start)+3;tail=s[start:end]
 tail=replace_once(tail,anchor,'''    if(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX){
        struct fileproc *fp;int e=fp_lookup(p,uap->fd,&fp,0);if(e)return e;
        bool pidfd=FILEGLOB_DTYPE(fp->fp_glob)==DTYPE_RDXNU_PIDFD;fp_drop(p,uap->fd,fp,0);
        if(pidfd){struct rd_linux_statfs out={.type=0x09041934,.bsize=PAGE_SIZE,.namelen=255,.frsize=PAGE_SIZE,.flags=0x20};
            return copyout(&out,uap->buf,sizeof(out));}
    }
'''+anchor);s=s[:start]+tail+s[end:]
 # fdinfo names a caller-owned descriptor slot, not a retained process pointer.
 s=replace_once(s,'RD_RT_FD_DIR,RD_RT_FD_LINK,','RD_RT_FD_DIR,RD_RT_FD_LINK,RD_RT_FDINFO_DIR,RD_RT_FDINFO,')
 s=replace_once(s,'else if(rd_rt_name(ap->a_cnp,"fd"))key=RD_RT_FD_DIR;','else if(rd_rt_name(ap->a_cnp,"fd"))key=RD_RT_FD_DIR;\n        else if(rd_rt_name(ap->a_cnp,"fdinfo"))key=RD_RT_FDINFO_DIR;')
 s=s.replace('if(parent->key==RD_RT_FD_DIR){','if(parent->key==RD_RT_FD_DIR||parent->key==RD_RT_FDINFO_DIR){')
 s=replace_once(s,'rd_rt_node_get(parent->fs,RD_RT_FD_LINK,parent->pid,','rd_rt_node_get(parent->fs,parent->key==RD_RT_FD_DIR?RD_RT_FD_LINK:RD_RT_FDINFO,parent->pid,')
 s=s.replace('if(node->key==RD_RT_FD_DIR)', 'if(node->key==RD_RT_FD_DIR||node->key==RD_RT_FDINFO_DIR)')
 s=replace_once(s,'fds[i],DT_LNK,(uint64_t)fds[i]+3,count)', 'fds[i],node->key==RD_RT_FD_DIR?DT_LNK:DT_REG,(uint64_t)fds[i]+3,count)')
 s=replace_once(s,'key==RD_RT_ROOT||key==RD_RT_PROCESS||key==RD_RT_FD_DIR','key==RD_RT_ROOT||key==RD_RT_PROCESS||key==RD_RT_FD_DIR||key==RD_RT_FDINFO_DIR')
 s=replace_once(s,'    if(node->pid){target=rd_rt_target(node);','''    if(node->key==RD_RT_FDINFO){
        if(proc_uniqueid(vfs_context_proc(ctx))!=node->unique){error=EACCES;goto done;}
        error=rd_linux_pidfd_fdinfo(vfs_context_proc(ctx),node->fd,text,4096);
        if(!error){length=(int)strlen(text);uint64_t offset=uio_offset(ap->a_uio);if(offset<(uint64_t)length)error=uiomove(text+offset,(int)MIN((uint64_t)uio_resid(ap->a_uio),(uint64_t)length-offset),ap->a_uio);}
        goto done;
    }
    if(node->pid){target=rd_rt_target(node);''')
 s=replace_once(s,'{"fd",RD_RT_FD_DIR}};','{"fd",RD_RT_FD_DIR},{"fdinfo",RD_RT_FDINFO_DIR}};')
 s=replace_once(s,'key==RD_RT_FD_DIR||key==RD_RT_NS_DIR?DT_DIR:DT_REG','key==RD_RT_FD_DIR||key==RD_RT_FDINFO_DIR||key==RD_RT_NS_DIR?DT_DIR:DT_REG')
 edits[path]=(before,s.encode());return edits
