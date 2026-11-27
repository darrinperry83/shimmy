/* Independent Linux devpts indices, backed by XNU's native PTY allocator,
 * line discipline, wait queues, sessions and native fileglob lifetimes. */
#include <sys/ttycom.h>
#define RD_TIOCGPTN _IOR('R',110,int)
#define RD_TIOCSPTLCK _IOW('R',111,int)
#define RD_TIOCGPTLCK _IOR('R',112,int)
static int rd_pts_clone(struct rd_dev_mount *fs,vnode_t parent,struct componentname *cn,vnode_t *out)
{
    *out=NULLVP;vnode_t backing=NULLVP;int error=rd_dev_host_lookup("/dev/ptmx",&backing);if(error)return error;
    error=vnode_ref(backing);if(error){vnode_put(backing);return error;}
    dev_t dev=vnode_specrdev(backing);vnode_put(backing);
    lck_mtx_lock(&fs->lock);
    /* Hidden clone vnodes have the template inode and metadata, but their
     * native device identity belongs to this particular open attempt. */
    struct rd_dev_node *node=rd_dev_allocate_locked(fs,0,"ptmx-clone",10,VCHR,fs->nodes[1].mode,fs->nodes[1].uid,fs->nodes[1].gid);
    if(!node)error=ENOSPC;
    else{node->hidden=true;node->master=true;node->pty_locked=true;node->native_dev=dev;node->linux_dev=makedev(5,2);
        node->ino=fs->nodes[1].ino;node->backing=backing;error=rd_dev_get_locked(node,parent,cn,out);
        if(error){node->deleted=true;node->backing=NULLVP;}}
    lck_mtx_unlock(&fs->lock);if(error)vnode_rele(backing);return error;
}
static int rd_pts_open(struct vnop_open_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;
    if(node->slave){lck_mtx_lock(&fs->lock);bool locked=fs->nodes[node->peer].pty_locked;
        lck_mtx_unlock(&fs->lock);return locked?EIO:spec_open(ap);}
    int error=spec_open(ap);if(error)return error;
    char name[128]={};struct vnop_ioctl_args query={.a_vp=ap->a_vp,.a_command=TIOCPTYGNAME,.a_data=name,.a_fflag=ap->a_mode,.a_context=ap->a_context};
    error=spec_ioctl(&query);vnode_t backing=NULLVP;
    if(!error)error=rd_dev_host_lookup(name,&backing);
    dev_t dev=backing?vnode_specrdev(backing):0;if(backing)vnode_put(backing);
    if(!error){lck_mtx_lock(&fs->lock);unsigned index;
        for(index=0;index<fs->pty.maximum;index++){
            bool occupied=false;
            for(unsigned i=1;i<fs->capacity;i++)if(fs->nodes[i].used&&fs->nodes[i].slave&&fs->nodes[i].pty_index==index&&
                (!fs->nodes[i].deleted||fs->nodes[i].vp||fs->nodes[i].refs||fs->nodes[i].creating)){occupied=true;break;}
            if(!occupied)break;
        }
        if(index==fs->pty.maximum)error=ENOSPC;
        else{char number[24];snprintf(number,sizeof(number),"%u",index);
            struct rd_dev_node *slave=rd_dev_allocate_locked(fs,0,number,strlen(number),VCHR,fs->pty.mode,
                kauth_cred_getuid(vfs_context_ucred(ap->a_context)),fs->pty.gid==UINT32_MAX?kauth_cred_getgid(vfs_context_ucred(ap->a_context)):fs->pty.gid);
            if(!slave)error=ENOSPC;
            else{node->pty_open=true;node->pty_index=index;node->peer=(unsigned)(slave-fs->nodes);
                slave->slave=true;slave->peer=(unsigned)(node-fs->nodes);slave->pty_index=index;slave->native_dev=dev;
                slave->linux_dev=makedev(136+index/256,index%256);}
        }lck_mtx_unlock(&fs->lock);
    }
    if(error){struct vnop_close_args close={.a_vp=ap->a_vp,.a_fflag=ap->a_mode,.a_context=ap->a_context};(void)spec_close(&close);}
    return error;
}
static int rd_pts_close(struct vnop_close_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;
    int error=spec_close(ap);
    if(node->master){lck_mtx_lock(&fs->lock);node->pty_open=false;if(node->peer)fs->nodes[node->peer].deleted=true;lck_mtx_unlock(&fs->lock);}
    return error;
}
static int rd_dev_ioctl(struct vnop_ioctl_args *ap)
{
    struct rd_dev_node *node=vnode_fsnode(ap->a_vp);struct rd_dev_mount *fs=node->fs;
    if(ap->a_command==RD_TIOCGPTN||ap->a_command==RD_TIOCSPTLCK||ap->a_command==RD_TIOCGPTLCK){
        if(!node->master)return ENOTTY;
        lck_mtx_lock(&fs->lock);int error=0;
        if(!node->pty_open)error=EIO;
        else if(ap->a_command==RD_TIOCGPTN)*(int *)ap->a_data=(int)node->pty_index;
        else if(ap->a_command==RD_TIOCGPTLCK)*(int *)ap->a_data=node->pty_locked;
        else if(*(int *)ap->a_data)node->pty_locked=true;
        else{struct vnop_ioctl_args unlock=*ap;unlock.a_command=TIOCPTYUNLK;
            /* Native PTY code may allocate or take tty locks. Keep all native
             * driver operations outside our namespace mutex. */
            lck_mtx_unlock(&fs->lock);error=spec_ioctl(&unlock);lck_mtx_lock(&fs->lock);
            if(!error)node->pty_locked=false;
        }lck_mtx_unlock(&fs->lock);return error;
    }
    if(node->master&&(ap->a_command==TIOCGETA||ap->a_command==TIOCSETA||ap->a_command==TIOCSETAW||
        ap->a_command==TIOCSETAF||ap->a_command==TIOCGWINSZ||ap->a_command==TIOCSWINSZ)){
        vnode_t slave=NULLVP;lck_mtx_lock(&fs->lock);int error=node->peer?rd_dev_get_locked(&fs->nodes[node->peer],NULLVP,NULL,&slave):EIO;
        lck_mtx_unlock(&fs->lock);if(error)return error;
        struct vnop_ioctl_args query=*ap;query.a_vp=slave;error=spec_ioctl(&query);vnode_put(slave);return error;
    }
    return node->type==VCHR?spec_ioctl(ap):ENOTTY;
}
