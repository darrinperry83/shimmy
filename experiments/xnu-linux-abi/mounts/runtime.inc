/* Kernel VFS foundation for Linux runtime filesystems. Native vnodes own open
 * files and offsets; backend records describe kernel objects, never host files
 * populated to resemble procfs. Additional backends share this lifecycle. */
#include <sys/vnode_if.h>
#include <sys/dirent.h>
#include <sys/file_internal.h>
#include <sys/user.h>
#include <net/if.h>
#include <net/kpi_interface.h>
#include <uuid/uuid.h>
extern uuid_string_t bootsessionuuid_string;
extern int thread_max;
void rd_linux_signal_status(proc_t,uint64_t *,uint64_t *,uint64_t *);
int rd_linux_cpu_list(char *,size_t,bool);
int rd_linux_uevent_publish(uint64_t,const char *,const char *,const char *);
void rd_linux_cap_status(kauth_cred_t,unsigned *,unsigned *,unsigned *,unsigned *,unsigned *);
typedef int (*rd_rt_vop_fn)(void *);
pid_t rd_linux_pid_public(proc_t,pid_t);
pid_t rd_linux_pid_visible(proc_t,proc_t);
pid_t rd_linux_pid_parent(proc_t);
proc_t rd_linux_pid_resolve(proc_t,pid_t);
#include "rdxnu_linux_procstat.h"
enum rd_rt_key {RD_RT_ROOT=1,RD_RT_SELF,RD_RT_FILESYSTEMS,RD_RT_PROCESS,
    RD_RT_STATUS,RD_RT_COMM,RD_RT_UID_MAP,RD_RT_GID_MAP,RD_RT_MOUNTS_LINK,
    RD_RT_MOUNTINFO,RD_RT_MOUNTS,RD_RT_FD_DIR,RD_RT_FD_LINK,RD_RT_CGROUP,RD_RT_CMDLINE,RD_RT_STAT,
    RD_RT_SYS,RD_RT_KERNEL,RD_RT_RANDOM,RD_RT_BOOT_ID,RD_RT_UUID,RD_RT_HOSTNAME,
    RD_RT_EXE,RD_RT_OVERFLOWUID,RD_RT_OVERFLOWGID,RD_RT_DOMAINNAME,RD_RT_NS_DIR,RD_RT_UTS_NS,
    RD_RT_SYS_FS,RD_RT_FILE_MAX,RD_RT_NR_OPEN,RD_RT_FILE_NR,RD_RT_PID_MAX,RD_RT_THREADS_MAX,
    RD_RT_CAP_LAST,
    RD_SYS_FS=100,RD_SYS_CGROUP,RD_SYS_DEVICES,RD_SYS_SYSTEM,RD_SYS_CPU,
    RD_SYS_ONLINE,RD_SYS_POSSIBLE,RD_SYS_PRESENT,RD_SYS_KERNEL,RD_SYS_DEV,
    RD_SYS_CHAR,RD_SYS_BLOCK,RD_SYS_CLASS,RD_SYS_BUS,RD_SYS_CPU0,RD_SYS_CPU0_UEVENT,
    RD_SYS_CLASS_NET,RD_SYS_VIRTUAL,RD_SYS_VIRTUAL_NET,
    RD_SYS_NET_ALIAS,RD_SYS_NET_INTERFACE,RD_SYS_NET_SUBSYSTEM,RD_SYS_NET_UEVENT,
    RD_SYS_NET_IFINDEX,RD_SYS_NET_TYPE,RD_SYS_NET_ADDRESS,RD_SYS_NET_FLAGS,
    RD_SYS_NET_MTU,RD_SYS_NET_OPERSTATE,RD_SYS_NET_CARRIER};
#define RD_SYS_LAST RD_SYS_VIRTUAL_NET
#define RD_SYS_NODE_COUNT (RD_SYS_LAST-RD_SYS_FS+1)
#define RD_RT_STATIC_COUNT (RD_SYS_NODE_COUNT+RD_RT_CAP_LAST-RD_RT_SYS+1)
static LCK_GRP_DECLARE(rd_rt_nodes_group,"rd_linux_runtime_nodes");
struct rd_rt_mount {lck_mtx_t nodes_lock;vnode_t sysnodes[RD_RT_STATIC_COUNT];uint32_t sysvid[RD_RT_STATIC_COUNT];mount_t mp;vnode_t root;uint64_t domain;struct rd_linux_domain *owner;struct rd_pidns *pid_view;bool sysfs;struct timespec created;};
struct rd_rt_node {struct rd_rt_mount *fs;enum rd_rt_key key;pid_t pid;uint64_t unique,ino;enum vtype type;mode_t mode;int fd;
    ifnet_t interface;char ifname[IFNAMSIZ];struct rd_utsns *uts;};
static const struct rd_sys_entry {enum rd_rt_key parent,key;const char *name;bool file;} rd_sys_entries[]={
    {RD_RT_ROOT,RD_SYS_FS,"fs",false},{RD_SYS_FS,RD_SYS_CGROUP,"cgroup",false},
    {RD_RT_ROOT,RD_SYS_DEVICES,"devices",false},{RD_SYS_DEVICES,RD_SYS_SYSTEM,"system",false},
    {RD_SYS_SYSTEM,RD_SYS_CPU,"cpu",false},{RD_SYS_CPU,RD_SYS_ONLINE,"online",true},
    {RD_SYS_CPU,RD_SYS_POSSIBLE,"possible",true},{RD_SYS_CPU,RD_SYS_PRESENT,"present",true},
    {RD_SYS_CPU,RD_SYS_CPU0,"cpu0",false},{RD_SYS_CPU0,RD_SYS_CPU0_UEVENT,"uevent",true},
    {RD_RT_ROOT,RD_SYS_KERNEL,"kernel",false},{RD_RT_ROOT,RD_SYS_DEV,"dev",false},
    {RD_SYS_DEV,RD_SYS_CHAR,"char",false},{RD_SYS_DEV,RD_SYS_BLOCK,"block",false},
    {RD_RT_ROOT,RD_SYS_CLASS,"class",false},{RD_RT_ROOT,RD_SYS_BUS,"bus",false},
    {RD_SYS_CLASS,RD_SYS_CLASS_NET,"net",false},{RD_SYS_DEVICES,RD_SYS_VIRTUAL,"virtual",false},
    {RD_SYS_VIRTUAL,RD_SYS_VIRTUAL_NET,"net",false}};
static const struct rd_sys_entry rd_proc_sys_entries[]={
    {RD_RT_ROOT,RD_RT_SYS,"sys",false},{RD_RT_SYS,RD_RT_KERNEL,"kernel",false},
    {RD_RT_KERNEL,RD_RT_HOSTNAME,"hostname",true},{RD_RT_KERNEL,RD_RT_RANDOM,"random",false},
    {RD_RT_KERNEL,RD_RT_OVERFLOWUID,"overflowuid",true},
    {RD_RT_KERNEL,RD_RT_OVERFLOWGID,"overflowgid",true},
    {RD_RT_KERNEL,RD_RT_DOMAINNAME,"domainname",true},
    {RD_RT_KERNEL,RD_RT_PID_MAX,"pid_max",true},
    {RD_RT_KERNEL,RD_RT_THREADS_MAX,"threads-max",true},
    {RD_RT_KERNEL,RD_RT_CAP_LAST,"cap_last_cap",true},
    {RD_RT_SYS,RD_RT_SYS_FS,"fs",false},
    {RD_RT_SYS_FS,RD_RT_FILE_MAX,"file-max",true},
    {RD_RT_SYS_FS,RD_RT_NR_OPEN,"nr_open",true},
    {RD_RT_SYS_FS,RD_RT_FILE_NR,"file-nr",true},
    {RD_RT_RANDOM,RD_RT_BOOT_ID,"boot_id",true},
    {RD_RT_RANDOM,RD_RT_UUID,"uuid",true}};
static bool rd_rt_static_node(struct rd_rt_mount *fs,enum rd_rt_key key)
{
    if(fs->sysfs)return key>=RD_SYS_FS&&key<=RD_SYS_LAST;
    for(unsigned i=0;i<sizeof(rd_proc_sys_entries)/sizeof(rd_proc_sys_entries[0]);i++)
        if(rd_proc_sys_entries[i].key==key)return true;
    return false;
}
static bool rd_rt_sys_dir(enum rd_rt_key key)
{return key==RD_RT_SYS||key==RD_RT_KERNEL||key==RD_RT_RANDOM||key==RD_RT_SYS_FS;}
static unsigned rd_rt_static_slot(struct rd_rt_mount *fs,enum rd_rt_key key)
{return fs->sysfs?(unsigned)(key-RD_SYS_FS):RD_SYS_NODE_COUNT+(unsigned)(key-RD_RT_SYS);}
static int (**rd_rt_vnode_ops)(void *);
static int rd_rt_node_get(struct rd_rt_mount *,enum rd_rt_key,pid_t,uint64_t,ifnet_t,vnode_t,struct componentname *,vnode_t *);
static int rd_rt_access(struct rd_rt_mount *fs,vfs_context_t ctx)
{
    proc_t p=vfs_context_proc(ctx);
    if(rd_linux_domain_id(p)==fs->domain)return 0;
    /* Native host root retains administration of its VFS mounts, including
     * inspection and cleanup after the owning Linux domain has exited. */
    if(!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)&&
        !suser(vfs_context_ucred(ctx),NULL))return 0;
    return EACCES;
}
static proc_t rd_rt_target(struct rd_rt_node *node)
{
    proc_t p=rd_pidns_resolve(node->fs->owner,node->fs->pid_view,node->pid);
    if(p&&proc_uniqueid(p)!=node->unique){proc_rele(p);p=PROC_NULL;}
    return p;
}
static int rd_rt_default(void *args){(void)args;return ENOTSUP;}
static int rd_rt_nop(void *args){(void)args;return 0;}
static int rd_rt_uevent_writer(struct rd_rt_node *node,vfs_context_t ctx)
{
    if(vfs_isrdonly(node->fs->mp))return EROFS;
    if(rd_linux_domain_id(vfs_context_proc(ctx))!=node->fs->domain)return EACCES;
    return suser(vfs_context_ucred(ctx),NULL);
}
static int rd_rt_threads(proc_t p)
{int count=0;struct uthread *thread;proc_lock(p);TAILQ_FOREACH(thread,&p->p_uthlist,uu_list)count++;proc_unlock(p);return count;}
/* RDXNU_NETWORK_SYSFS */
static int rd_rt_open(struct vnop_open_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);
    int error=rd_rt_access(node->fs,ap->a_context);if(error)return error;
    if(node->interface&&!rd_rt_net_live(node))return ENOENT;
    if((node->key==RD_SYS_CPU0_UEVENT||node->key==RD_SYS_NET_UEVENT)&&(ap->a_mode&FWRITE))
        return rd_rt_uevent_writer(node,ap->a_context);
    return (ap->a_mode&FWRITE)?((node->key==RD_RT_BOOT_ID||node->key==RD_RT_UUID)?EACCES:EPERM):0;
}
static int rd_rt_reclaim(struct vnop_reclaim_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);
    if(rd_rt_static_node(node->fs,node->key)){
        struct rd_rt_mount *fs=node->fs;unsigned slot=rd_rt_static_slot(node->fs,node->key);
        lck_mtx_lock(&fs->nodes_lock);if(fs->sysnodes[slot]==ap->a_vp)fs->sysnodes[slot]=NULLVP;lck_mtx_unlock(&fs->nodes_lock);
    }
    if(node->interface)ifnet_release(node->interface);
    rd_linux_uts_release(node->uts);
    vnode_clearfsnode(ap->a_vp);kfree_type(struct rd_rt_node,node);return 0;
}
static int rd_rt_inactive(struct vnop_inactive_args *ap)
{/* Static sysfs and proc directories remain discoverable while inactive. Native vnode
   * reclamation removes weak entries; no use reference can pin an unmount. */
 struct rd_rt_node *node=vnode_fsnode(ap->a_vp);
 if(!vnode_isvroot(ap->a_vp)&&!rd_rt_static_node(node->fs,node->key))vnode_recycle(ap->a_vp);return 0;}
static int rd_rt_getattr(struct vnop_getattr_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);struct vnode_attr *va=ap->a_vap;
    int error=rd_rt_access(node->fs,ap->a_context);if(error)return error;
    if(node->interface&&!rd_rt_net_live(node))return ENOENT;
    uid_t uid=0;gid_t gid=0;
    if(node->pid){proc_t p=rd_rt_target(node);if(!p)return ENOENT;
        kauth_cred_t cred=kauth_cred_proc_ref(p);uid=kauth_cred_getruid(cred);gid=kauth_cred_getrgid(cred);kauth_cred_unref(&cred);proc_rele(p);}
    VATTR_RETURN(va,va_type,node->type);VATTR_RETURN(va,va_mode,node->mode);
    VATTR_RETURN(va,va_uid,uid);VATTR_RETURN(va,va_gid,gid);
    VATTR_RETURN(va,va_fileid,node->ino);VATTR_RETURN(va,va_nlink,node->type==VDIR?2:1);
    VATTR_RETURN(va,va_fsid,node->fs->mp->mnt_vfsstat.f_fsid.val[0]);VATTR_RETURN(va,va_rdev,0);
    uint64_t size=node->key==RD_RT_MOUNTS_LINK?11:0;if(node->key==RD_RT_SELF){char link[32];size=snprintf(link,sizeof(link),"%d",rd_pidns_project(node->fs->owner,node->fs->pid_view,vfs_context_proc(ap->a_context)));}
    if(node->interface){
        if(node->type==VLNK){char link[64];int length=rd_rt_net_link(node,link,sizeof(link));if(length<0)return -length;size=(uint64_t)length;}
        else if(node->type==VREG)size=PAGE_SIZE;
    }
    VATTR_RETURN(va,va_data_size,size);VATTR_RETURN(va,va_data_alloc,0);VATTR_RETURN(va,va_iosize,PAGE_SIZE);
    VATTR_RETURN(va,va_create_time,node->fs->created);VATTR_RETURN(va,va_modify_time,node->fs->created);
    VATTR_RETURN(va,va_access_time,node->fs->created);VATTR_RETURN(va,va_change_time,node->fs->created);
    VATTR_RETURN(va,va_flags,0);VATTR_RETURN(va,va_gen,0);VATTR_RETURN(va,va_acl,NULL);
    return 0;
}
static bool rd_rt_name(struct componentname *cn,const char *name)
{size_t length=strlen(name);return cn->cn_namelen==length&&!memcmp(cn->cn_nameptr,name,length);}
/* XNU copies an exec shadow's file table without CLOEXEC entries before image
 * lookup. Linux resolves the executable first, then closes those entries. Use
 * the executing caller's table only for its same-identity unpublished shadow. */
static proc_t rd_rt_fd_proc(vfs_context_t ctx)
{
    proc_t p=vfs_context_proc(ctx),caller=current_proc();
    return proc_is_shadow(p)&&proc_uniqueid(p)==proc_uniqueid(caller)?caller:p;
}
static int rd_rt_uts_handle(struct rd_rt_node *dir,vfs_context_t ctx,struct rd_utsns **out)
{
    proc_t caller=vfs_context_proc(ctx);
    if(dir->unique!=proc_uniqueid(caller)&&rd_linux_uts_authorize(caller))return EACCES;
    proc_t target=rd_rt_target(dir);
    if(!target)return ENOENT;
    *out=rd_linux_uts_hold(target);
    proc_rele(target);
    return *out?0:ENOENT;
}
static int rd_rt_lookup(struct vnop_lookup_args *ap)
{
    *ap->a_vpp=NULLVP;struct rd_rt_node *parent=vnode_fsnode(ap->a_dvp);vfs_context_t ctx=ap->a_context;
    int error=rd_rt_access(parent->fs,ctx);if(error)return error;
    /* CREATE must resolve an existing sysfs node before native mkdir can
     * report EEXIST or cross its mounted writable child. Missing final names
     * still fail EROFS; this does not enable writes to the sysfs view. */
    if(ap->a_cnp->cn_nameiop!=LOOKUP&&(ap->a_cnp->cn_flags&ISLASTCN)&&
        !(parent->fs->sysfs&&ap->a_cnp->cn_nameiop==CREATE))return EROFS;
    if(rd_rt_name(ap->a_cnp,".")){error=vnode_get(ap->a_dvp);if(!error)*ap->a_vpp=ap->a_dvp;return error;}
    if(parent->fs->sysfs){
        if(parent->interface||((parent->key==RD_SYS_CLASS_NET||parent->key==RD_SYS_VIRTUAL_NET)&&
            !rd_rt_name(ap->a_cnp,"..")))return rd_rt_net_lookup(parent,ap);
        enum rd_rt_key key=0;
        if(rd_rt_name(ap->a_cnp,"..")){
            key=RD_RT_ROOT;
            for(unsigned i=0;i<sizeof(rd_sys_entries)/sizeof(rd_sys_entries[0]);i++)
                if(rd_sys_entries[i].key==parent->key){key=rd_sys_entries[i].parent;break;}
        }else for(unsigned i=0;i<sizeof(rd_sys_entries)/sizeof(rd_sys_entries[0]);i++)
            if(rd_sys_entries[i].parent==parent->key&&rd_rt_name(ap->a_cnp,rd_sys_entries[i].name)){key=rd_sys_entries[i].key;break;}
        if(!key)return ap->a_cnp->cn_nameiop==CREATE&&(ap->a_cnp->cn_flags&ISLASTCN)?EROFS:ENOENT;
        return rd_rt_node_get(parent->fs,key,0,0,NULL,ap->a_dvp,ap->a_cnp,ap->a_vpp);
    }
    if(rd_rt_name(ap->a_cnp,"..")){
        enum rd_rt_key key=parent->key==RD_RT_PROCESS?RD_RT_ROOT:RD_RT_PROCESS;
        if(parent->key==RD_RT_ROOT)key=RD_RT_ROOT;
        for(unsigned i=0;i<sizeof(rd_proc_sys_entries)/sizeof(rd_proc_sys_entries[0]);i++)
            if(rd_proc_sys_entries[i].key==parent->key){key=rd_proc_sys_entries[i].parent;break;}
        return rd_rt_node_get(parent->fs,key,key==RD_RT_ROOT?0:parent->pid,key==RD_RT_ROOT?0:parent->unique,NULL,NULLVP,NULL,ap->a_vpp);
    }
    enum rd_rt_key key=0;pid_t pid=parent->pid;uint64_t unique=parent->unique;
    if(parent->key==RD_RT_ROOT){
        if(rd_rt_name(ap->a_cnp,"self"))key=RD_RT_SELF;
        else if(rd_rt_name(ap->a_cnp,"cmdline"))key=RD_RT_CMDLINE;
        else if(rd_rt_name(ap->a_cnp,"filesystems"))key=RD_RT_FILESYSTEMS;
        else if(rd_rt_name(ap->a_cnp,"mounts"))key=RD_RT_MOUNTS_LINK;
        else if(rd_rt_name(ap->a_cnp,"sys"))key=RD_RT_SYS;
        else{
            uint64_t number=0;
            for(unsigned i=0;i<ap->a_cnp->cn_namelen;i++){unsigned d=ap->a_cnp->cn_nameptr[i]-'0';if(d>9||number>(INT32_MAX-d)/10)return ENOENT;number=number*10+d;}
            if(!number)return ENOENT;
            proc_t p=rd_pidns_resolve(parent->fs->owner,parent->fs->pid_view,(pid_t)number);if(!p)return ENOENT;
            pid=(pid_t)number;unique=proc_uniqueid(p);proc_rele(p);key=RD_RT_PROCESS;
        }
    }else if(rd_rt_sys_dir(parent->key)){
        for(unsigned i=0;i<sizeof(rd_proc_sys_entries)/sizeof(rd_proc_sys_entries[0]);i++)
            if(rd_proc_sys_entries[i].parent==parent->key&&rd_rt_name(ap->a_cnp,rd_proc_sys_entries[i].name)){key=rd_proc_sys_entries[i].key;break;}
    }else if(parent->key==RD_RT_PROCESS){
        if(rd_rt_name(ap->a_cnp,"status"))key=RD_RT_STATUS;
        else if(rd_rt_name(ap->a_cnp,"exe")&&
            parent->unique==proc_uniqueid(vfs_context_proc(ap->a_context)))key=RD_RT_EXE;
        else if(rd_rt_name(ap->a_cnp,"stat"))key=RD_RT_STAT;
        else if(rd_rt_name(ap->a_cnp,"comm"))key=RD_RT_COMM;
        else if(rd_rt_name(ap->a_cnp,"cgroup"))key=RD_RT_CGROUP;
        else if(rd_rt_name(ap->a_cnp,"uid_map"))key=RD_RT_UID_MAP;
        else if(rd_rt_name(ap->a_cnp,"gid_map"))key=RD_RT_GID_MAP;
        else if(rd_rt_name(ap->a_cnp,"fd"))key=RD_RT_FD_DIR;
        else if(rd_rt_name(ap->a_cnp,"ns"))key=RD_RT_NS_DIR;
        else if(rd_rt_name(ap->a_cnp,"mountinfo"))key=RD_RT_MOUNTINFO;
        else if(rd_rt_name(ap->a_cnp,"mounts"))key=RD_RT_MOUNTS;
    }
    if(parent->key==RD_RT_FD_DIR){
        if(parent->unique!=proc_uniqueid(vfs_context_proc(ctx)))return EACCES;
        uint64_t fd=0;for(unsigned i=0;i<ap->a_cnp->cn_namelen;i++){
            unsigned digit=ap->a_cnp->cn_nameptr[i]-'0';if(digit>9||fd>(INT32_MAX-digit)/10)return ENOENT;fd=fd*10+digit;}
        if(fd>=(1U<<24)||parent->unique>=(1ULL<<39))return EOVERFLOW;
        proc_t target=rd_rt_target(parent);if(!target)return ENOENT;
        /* exec lookup uses XNU's unpublished shadow proc. It preserves the
         * process unique ID but has a different proc pointer from proc_find.
         * The identity checks above authorize self access across that handoff. */
        proc_rele(target);
        struct fileproc *fp=NULL;int error=fp_lookup(rd_rt_fd_proc(ctx),(int)fd,&fp,0);
        if(error)return ENOENT;fp_drop(vfs_context_proc(ctx),(int)fd,fp,0);
        error=rd_rt_node_get(parent->fs,RD_RT_FD_LINK,parent->pid,parent->unique,NULL,ap->a_dvp,ap->a_cnp,ap->a_vpp);
        if(!error){struct rd_rt_node *link=vnode_fsnode(*ap->a_vpp);link->fd=(int)fd;link->ino=(1ULL<<63)|(parent->unique<<24)|(uint64_t)fd;}
        return error;
    }
    if(parent->key==RD_RT_NS_DIR&&rd_rt_name(ap->a_cnp,"uts")){
        struct rd_utsns *ns=NULL;
        error=rd_rt_uts_handle(parent,ctx,&ns);
        if(error)return error;
        error=rd_rt_node_get(parent->fs,RD_RT_UTS_NS,0,0,NULL,ap->a_dvp,ap->a_cnp,ap->a_vpp);
        if(!error){
            struct rd_rt_node *handle=vnode_fsnode(*ap->a_vpp);
            handle->uts=ns;
            handle->ino=rd_linux_uts_ino(ns);
        }else rd_linux_uts_release(ns);
        return error;
    }
    if(!key)return ENOENT;
    return rd_rt_node_get(parent->fs,key,pid,unique,NULL,ap->a_dvp,ap->a_cnp,ap->a_vpp);
}
int rd_linux_setns(proc_t p,int fd,int type)
{
    struct fileproc *fp=NULL;
    vnode_t vp=NULLVP;
    int error=fp_getfvp(p,fd,&fp,&vp);
    if(error)return error==ENOTSUP?EINVAL:error;
    struct rd_rt_node *node=vp->v_op==rd_rt_vnode_ops?vnode_fsnode(vp):NULL;
    if(!node||node->key!=RD_RT_UTS_NS||(type&&type!=RD_CLONE_NEWUTS))error=EINVAL;
    else if(node->fs->domain!=rd_linux_domain_id(p))error=EPERM;
    else error=rd_linux_uts_join(p,node->uts);
    fp_drop(p,fd,fp,0);
    return error;
}
/* A proc fd link names the native descriptor slot. Resolve under a fileproc
 * reference, then retain the vnode before releasing the slot reference. This
 * supports reopening an unlinked vnode without path reconstruction or dup. */
int rd_linux_procfd_resolve(vnode_t link,vnode_t *out,vfs_context_t ctx)
{
    *out=NULLVP;
    if(strcmp(vnode_mount(link)->mnt_vfsstat.f_fstypename,"rdprocfs"))return ENOTSUP;
    struct rd_rt_node *node=vnode_fsnode(link);
    if(node->key!=RD_RT_FD_LINK)return ENOTSUP;
    int error=rd_rt_access(node->fs,ctx);if(error)return error;
    proc_t p=rd_rt_fd_proc(ctx);
    if(proc_uniqueid(p)!=node->unique)return EACCES;
    struct fileproc *fp=NULL;vnode_t target=NULLVP;
    error=fp_getfvp(p,node->fd,&fp,&target);if(error)return error==EBADF?ENOENT:error;
    error=vnode_getwithref(target);fp_drop(p,node->fd,fp,0);
    if(!error)*out=target;return error;
}
static int rd_rt_readlink(struct vnop_readlink_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);int error=rd_rt_access(node->fs,ap->a_context);if(error)return error;
    if(node->interface){
        if(!rd_rt_net_live(node))return ENOENT;
        char link[64];int length=rd_rt_net_link(node,link,sizeof(link));
        return length<0?-length:uiomove(link,length,ap->a_uio);
    }
    if(node->key==RD_RT_MOUNTS_LINK)return uiomove("self/mounts",11,ap->a_uio);
    if(node->key==RD_RT_EXE){
        proc_t p=vfs_context_proc(ap->a_context);
        if(proc_uniqueid(p)!=node->unique)return EACCES;
        proc_lock(p);
        vnode_t target=p->p_textvp;
        uint32_t vid=target?vnode_vid(target):0;
        proc_unlock(p);
        if(!target||vnode_getwithvid(target,vid))return ENOENT;
        char *path=kalloc_data(MAXPATHLEN,Z_WAITOK);
        if(!path){vnode_put(target);return ENOMEM;}
        int length=MAXPATHLEN;
        error=rd_linux_mount_build_path(p,target,path,MAXPATHLEN,&length,ap->a_context,NULLVP);
        vnode_put(target);
        if(!error)error=uiomove(path,(int)strlen(path),ap->a_uio);
        kfree_data(path,MAXPATHLEN);
        return error;
    }
    if(node->key==RD_RT_FD_LINK){
        vnode_t target=NULLVP;error=rd_linux_procfd_resolve(ap->a_vp,&target,ap->a_context);if(error)return error;
        char *path=kalloc_data(MAXPATHLEN,Z_WAITOK);if(!path){vnode_put(target);return ENOMEM;}
        int length=MAXPATHLEN;error=rd_linux_mount_build_path(vfs_context_proc(ap->a_context),
            target,path,MAXPATHLEN,&length,ap->a_context,NULLVP);vnode_put(target);
        if(!error)error=uiomove(path,(int)strlen(path),ap->a_uio);kfree_data(path,MAXPATHLEN);return error;
    }
    if(node->key!=RD_RT_SELF)return EINVAL;
    pid_t self=rd_pidns_project(node->fs->owner,node->fs->pid_view,vfs_context_proc(ap->a_context));
    if(!self)return ENOENT;
    char text[32];int length=snprintf(text,sizeof(text),"%d",self);
    return uiomove(text,length,ap->a_uio);
}
struct rd_rt_pid_entry {pid_t pid;uint64_t unique;};
struct rd_rt_pid_snapshot {struct rd_rt_mount *fs;pid_t after;size_t count,capacity;struct rd_rt_pid_entry *items;};
static int rd_rt_collect_pid(proc_t p,void *context)
{
    struct rd_rt_pid_snapshot *s=context;
    if(proc_is_shadow(p))return PROC_RETURNED;
    pid_t pid=rd_pidns_project(s->fs->owner,s->fs->pid_view,p);if(pid<=s->after)return PROC_RETURNED;
    struct rd_rt_pid_entry item={pid,proc_uniqueid(p)};size_t i;
    if(s->count<s->capacity){
        i=s->count++;s->items[i]=item;
        while(i){size_t parent=(i-1)/2;if(s->items[parent].pid>=item.pid)break;s->items[i]=s->items[parent];i=parent;}s->items[i]=item;
    }else if(s->capacity&&pid<s->items[0].pid){
        i=0;
        while(i*2+1<s->count){size_t child=i*2+1;if(child+1<s->count&&s->items[child+1].pid>s->items[child].pid)child++;
            if(s->items[child].pid<=item.pid)break;s->items[i]=s->items[child];i=child;}s->items[i]=item;
    }
    return PROC_RETURNED;
}
static int rd_rt_pid_compare(const void *a,const void *b)
{pid_t x=((const struct rd_rt_pid_entry *)a)->pid,y=((const struct rd_rt_pid_entry *)b)->pid;return x<y?-1:x>y;}
static int rd_rt_dirent(uio_t uio,const char *name,uint64_t ino,uint8_t type,uint64_t cookie,int *count)
{
    struct direntry entry={};size_t name_length=strlen(name);
    size_t bytes=(offsetof(struct direntry,d_name)+name_length+1+7)&~7ULL;
    if((size_t)uio_resid(uio)<bytes)return ERANGE;
    entry.d_ino=ino;entry.d_seekoff=cookie;entry.d_reclen=(uint16_t)bytes;
    entry.d_namlen=(uint16_t)name_length;entry.d_type=type;memcpy(entry.d_name,name,name_length+1);
    int error=uiomove((char *)&entry,(int)bytes,uio);if(!error){uio_setoffset(uio,cookie);(*count)++;}return error;
}
static int rd_rt_fds(struct rd_rt_node *node,uio_t uio,int *count,int *eof,vfs_context_t ctx)
{
    proc_t p=vfs_context_proc(ctx);
    if(node->unique!=proc_uniqueid(p))return EACCES;
    if(node->unique>=(1ULL<<39))return EOVERFLOW;
    off_t offset=uio_offset(uio);
    if(offset>(off_t)INT32_MAX+3){if(eof)*eof=1;return 0;}
    size_t capacity=MIN((size_t)uio_resid(uio)/32,(size_t)4096);
    if(!capacity)return ERANGE;
    uint32_t *fds=kalloc_data(capacity*sizeof(*fds),Z_WAITOK);
    if(!fds)return ENOMEM;
    size_t used=0;int next=offset>2?(int)(offset-2):0,limit;
    proc_fdlock(p);limit=p->p_fd.fd_afterlast;
    for(;next<limit&&used<capacity;next++)
        if(p->p_fd.fd_ofiles[next]&&!(p->p_fd.fd_ofileflags[next]&UF_RESERVED))fds[used++]=next;
    proc_fdunlock(p);
    int error=0;
    for(size_t i=0;i<used;i++){
        if(fds[i]>=(1U<<24)){error=EOVERFLOW;break;}
        char name[24];snprintf(name,sizeof(name),"%u",fds[i]);
        error=rd_rt_dirent(uio,name,(1ULL<<63)|(node->unique<<24)|fds[i],DT_LNK,(uint64_t)fds[i]+3,count);
        if(error)break;
    }
    if(!error&&next>=limit&&eof)*eof=1;
    kfree_data(fds,capacity*sizeof(*fds));return error;
}
static int rd_rt_readdir(struct vnop_readdir_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);int error=rd_rt_access(node->fs,ap->a_context);if(error)return error;
    if(!(ap->a_flags&VNODE_READDIR_EXTENDED))return ENOTSUP;
    if(node->type!=VDIR)return ENOTDIR;
    if(uio_offset(ap->a_uio)<0)return EINVAL;
    int count=0;uint64_t offset=uio_offset(ap->a_uio);
    if(offset<1){error=rd_rt_dirent(ap->a_uio,".",node->ino,DT_DIR,1,&count);if(error)goto done;}
    uint64_t parent_ino=RD_RT_ROOT;
    if(node->key==RD_RT_FD_DIR)parent_ino=(node->unique<<8)|RD_RT_PROCESS;
    if(node->key==RD_RT_NS_DIR)parent_ino=(node->unique<<8)|RD_RT_PROCESS;
    if(!node->fs->sysfs)for(unsigned i=0;i<sizeof(rd_proc_sys_entries)/sizeof(rd_proc_sys_entries[0]);i++)
        if(rd_proc_sys_entries[i].key==node->key){parent_ino=rd_proc_sys_entries[i].parent;break;}
    if(node->fs->sysfs)for(unsigned i=0;i<sizeof(rd_sys_entries)/sizeof(rd_sys_entries[0]);i++)
        if(rd_sys_entries[i].key==node->key){parent_ino=rd_sys_entries[i].parent;break;}
    if(node->key==RD_SYS_NET_INTERFACE)parent_ino=RD_SYS_VIRTUAL_NET;
    if(offset<2){error=rd_rt_dirent(ap->a_uio,"..",parent_ino,DT_DIR,2,&count);if(error)goto done;}
    if(node->key==RD_RT_FD_DIR){error=rd_rt_fds(node,ap->a_uio,&count,ap->a_eofflag,ap->a_context);goto done;}
    if(node->key==RD_RT_NS_DIR){
        if(offset<3){
            struct rd_utsns *ns=NULL;
            error=rd_rt_uts_handle(node,ap->a_context,&ns);
            if(error)goto done;
            error=rd_rt_dirent(ap->a_uio,"uts",rd_linux_uts_ino(ns),DT_REG,3,&count);
            rd_linux_uts_release(ns);
            if(error)goto done;
        }
        if(ap->a_eofflag)*ap->a_eofflag=1;
        goto done;
    }
    if(node->fs->sysfs){
        if(node->interface||node->key==RD_SYS_CLASS_NET||node->key==RD_SYS_VIRTUAL_NET){
            error=rd_rt_net_readdir(node,ap->a_uio,&count,ap->a_eofflag);goto done;
        }
        for(unsigned i=0;i<sizeof(rd_sys_entries)/sizeof(rd_sys_entries[0]);i++){
            const struct rd_sys_entry *entry=&rd_sys_entries[i];
            if(entry->parent==node->key&&offset<i+3){error=rd_rt_dirent(ap->a_uio,entry->name,entry->key,entry->file?DT_REG:DT_DIR,i+3,&count);if(error)goto done;}
        }
        if(ap->a_eofflag)*ap->a_eofflag=1;goto done;
    }
    if(rd_rt_sys_dir(node->key)){
        for(unsigned i=0;i<sizeof(rd_proc_sys_entries)/sizeof(rd_proc_sys_entries[0]);i++){
            const struct rd_sys_entry *entry=&rd_proc_sys_entries[i];
            if(entry->parent==node->key&&offset<i+3){error=rd_rt_dirent(ap->a_uio,entry->name,entry->key,entry->file?DT_REG:DT_DIR,i+3,&count);if(error)goto done;}
        }
        if(ap->a_eofflag)*ap->a_eofflag=1;goto done;
    }
    if(node->key==RD_RT_ROOT){
        if(offset<3){error=rd_rt_dirent(ap->a_uio,"self",RD_RT_SELF,DT_LNK,3,&count);if(error)goto done;}
        if(offset<4){error=rd_rt_dirent(ap->a_uio,"filesystems",RD_RT_FILESYSTEMS,DT_REG,4,&count);if(error)goto done;}
        if(offset<5){error=rd_rt_dirent(ap->a_uio,"mounts",RD_RT_MOUNTS_LINK,DT_LNK,5,&count);if(error)goto done;}
        if(offset<6){error=rd_rt_dirent(ap->a_uio,"cmdline",RD_RT_CMDLINE,DT_REG,6,&count);if(error)goto done;}
        if(offset<7){error=rd_rt_dirent(ap->a_uio,"sys",RD_RT_SYS,DT_DIR,7,&count);if(error)goto done;}
        if(offset>(uint64_t)INT32_MAX+16){if(ap->a_eofflag)*ap->a_eofflag=1;goto done;}
        size_t capacity=MIN((size_t)uio_resid(ap->a_uio)/24,(size_t)4096);
        if(!capacity){error=ERANGE;goto done;}
        struct rd_rt_pid_entry *items=kalloc_data(capacity*sizeof(*items),Z_WAITOK|Z_ZERO);
        if(!items){error=ENOMEM;goto done;}
        struct rd_rt_pid_snapshot s={node->fs,offset>=16?(pid_t)(offset-16):0,0,capacity,items};
        proc_iterate(PROC_ALLPROCLIST,rd_rt_collect_pid,&s,NULL,NULL);
        qsort(items,s.count,sizeof(*items),rd_rt_pid_compare);
        for(size_t i=0;i<s.count;i++){
            char name[24];snprintf(name,sizeof(name),"%d",items[i].pid);
            error=rd_rt_dirent(ap->a_uio,name,(items[i].unique<<8)|RD_RT_PROCESS,DT_DIR,(uint64_t)items[i].pid+16,&count);if(error)break;
        }
        if(!s.count&&ap->a_eofflag)*ap->a_eofflag=1;
        kfree_data(items,capacity*sizeof(*items));
    }else{
        static const struct {const char *name;enum rd_rt_key key;} children[]={
            {"cgroup",RD_RT_CGROUP},{"status",RD_RT_STATUS},{"stat",RD_RT_STAT},{"comm",RD_RT_COMM},{"uid_map",RD_RT_UID_MAP},{"gid_map",RD_RT_GID_MAP},
            {"ns",RD_RT_NS_DIR},{"mountinfo",RD_RT_MOUNTINFO},{"mounts",RD_RT_MOUNTS},{"fd",RD_RT_FD_DIR}};
        for(unsigned i=0;i<sizeof(children)/sizeof(children[0]);i++)if(offset<i+3){
            enum rd_rt_key key=children[i].key;
            error=rd_rt_dirent(ap->a_uio,children[i].name,(node->unique<<8)|key,
                key==RD_RT_FD_DIR||key==RD_RT_NS_DIR?DT_DIR:DT_REG,i+3,&count);
            if(error)goto done;
        }
        if(ap->a_eofflag)*ap->a_eofflag=1;
    }
done:
    if(ap->a_numdirent)*ap->a_numdirent=count;
    if(error==ERANGE)return count?0:EINVAL;return error;
}
static int rd_rt_read(struct vnop_read_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);vfs_context_t ctx=ap->a_context;
    int error=rd_rt_access(node->fs,ctx);if(error)return error;
    if(node->key==RD_RT_UTS_NS)return EINVAL;
    if(uio_offset(ap->a_uio)<0)return EINVAL;
    char *text=kalloc_data(4096,Z_WAITOK|Z_ZERO);if(!text)return ENOMEM;int length=0;
    proc_t target=PROC_NULL;
    if(node->pid){target=rd_rt_target(node);if(!target){error=ENOENT;goto done;}}
    if(node->key==RD_RT_MOUNTINFO||node->key==RD_RT_MOUNTS){
        if(target->p_fd.fd_rdir!=vfs_context_proc(ctx)->p_fd.fd_rdir)error=ENOTSUP;
        else error=rd_mount_report_read(ap->a_uio,ctx,target,node->key==RD_RT_MOUNTINFO);
        goto done;
    }
    if(node->interface){
        length=rd_rt_net_read(node,text,4096);
        if(length<0){error=-length;goto done;}
    }else if(node->key==RD_RT_BOOT_ID||node->key==RD_RT_UUID){
        /* The native boot identity is shared by every domain/mount. Random
         * UUID reads use XNU's CSPRNG and UUID flags, never a host-side file.
         * Generate on each read, matching Linux's proc_do_uuid even at a
         * nonzero offset; the regular proc offset logic below supplies EOF. */
        uuid_t value;
        if(node->key==RD_RT_BOOT_ID){if(uuid_parse(bootsessionuuid_string,value)){error=EIO;goto done;}}
        else uuid_generate_random(value);
        uuid_unparse_lower(value,text);text[36]='\n';length=37;
    }else if(node->key==RD_RT_HOSTNAME||node->key==RD_RT_DOMAINNAME){
        bool dns=node->key==RD_RT_DOMAINNAME;
        rd_linux_uts_names(vfs_context_proc(ctx),node->fs->owner,dns?NULL:text,dns?text:NULL);
        length=(int)strlen(text);
        text[length++]='\n';
    }else if(node->key==RD_RT_OVERFLOWUID||node->key==RD_RT_OVERFLOWGID){
        /* Expose the fixed Linux default; this does not create an ID mapping. */
        length=snprintf(text,4096,"65534\n");
    }else if(node->key==RD_RT_FILE_MAX){
        length=snprintf(text,4096,"%d\n",os_atomic_load(&maxfiles,relaxed));
    }else if(node->key==RD_RT_NR_OPEN){
        length=snprintf(text,4096,"%d\n",os_atomic_load(&maxfilesperproc,relaxed));
    }else if(node->key==RD_RT_FILE_NR){
        length=snprintf(text,4096,"%d\t0\t%d\n",os_atomic_load(&nfiles,relaxed),os_atomic_load(&maxfiles,relaxed));
    }else if(node->key==RD_RT_PID_MAX){
        length=snprintf(text,4096,"%d\n",PID_MAX);
    }else if(node->key==RD_RT_THREADS_MAX){
        length=snprintf(text,4096,"%d\n",thread_max);
    }else if(node->key==RD_RT_CAP_LAST){
        length=snprintf(text,4096,"%u\n",RD_LINUX_CAP_LAST);
    }else if(node->key==RD_SYS_CPU0_UEVENT){
        /* The CPU exposes no device-specific environment variables. */
        length=0;
    }else if(node->key==RD_SYS_ONLINE||node->key==RD_SYS_POSSIBLE||node->key==RD_SYS_PRESENT){
        length=rd_linux_cpu_list(text,4096,node->key==RD_SYS_ONLINE);
        if(length<0){error=EOVERFLOW;goto done;}
    }else if(node->key==RD_RT_FILESYSTEMS)length=snprintf(text,4096,"nodev\tproc\nnodev\ttmpfs\nnodev\tsysfs\nnodev\tcgroup2\n");
    else if(node->key==RD_RT_CMDLINE){
        size_t used=0;error=rd_linux_domain_cmdline(node->fs->owner,text,4096,&used);if(error)goto done;length=(int)used;
    }else if(node->key==RD_RT_CGROUP){
        error=rd_cg_process_path(target,text+3,4093);if(error)goto done;
        memcpy(text,"0::",3);length=(int)strlen(text);if(length+1>=4096){error=EOVERFLOW;goto done;}text[length++]='\n';text[length]=0;
    }else if(node->key==RD_RT_UID_MAP||node->key==RD_RT_GID_MAP){
        /* Linux user namespaces are not implemented: native UID/GID values
         * form this domain's unchanged initial identity mapping. */
        length=snprintf(text,4096,"         0          0 4294967295\n");
    }else if(node->key==RD_RT_STAT){
        length=rd_rt_stat(vfs_context_proc(ctx),node->fs->owner,node->fs->pid_view,target,text,4096);
        if(length<0){error=-length;goto done;}
    }else if(node->key==RD_RT_COMM)length=snprintf(text,4096,"%s\n",target->p_comm);
    else if(node->key==RD_RT_STATUS){
        kauth_cred_t cred=kauth_cred_proc_ref(target);
        unsigned effective,permitted,bounding,inheritable,ambient;
        uint64_t blocked,ignored,caught;
        rd_linux_cap_status(cred,&effective,&permitted,&bounding,&inheritable,&ambient);
        rd_linux_signal_status(target,&blocked,&ignored,&caught);
        char state=target->p_stat==SZOMB?'Z':target->p_stat==SSTOP?'T':target->p_stat==SSLEEP?'S':'R';
        length=snprintf(text,4096,"Name:\t%s\nState:\t%c\nTgid:\t%d\nPid:\t%d\nPPid:\t%d\nUid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\nThreads:\t%d\nNoNewPrivs:\t%d\n"
            "SigBlk:\t%016llx\nSigIgn:\t%016llx\nSigCgt:\t%016llx\n"
            "CapInh:\t%016x\nCapPrm:\t%016x\nCapEff:\t%016x\nCapBnd:\t%016x\nCapAmb:\t%016x\n",
            target->p_comm,state,node->pid,node->pid,rd_pidns_parent_in_view(node->fs->owner,node->fs->pid_view,target),kauth_cred_getruid(cred),kauth_cred_getuid(cred),kauth_cred_getsvuid(cred),kauth_cred_getuid(cred),kauth_cred_getrgid(cred),kauth_cred_getgid(cred),kauth_cred_getsvgid(cred),kauth_cred_getgid(cred),rd_rt_threads(target),
            (os_atomic_load(&target->p_ladvflag,acquire)&P_RDXNU_NO_NEW_PRIVS)!=0,
            (unsigned long long)blocked,(unsigned long long)ignored,(unsigned long long)caught,
            inheritable,permitted,effective,bounding,ambient);
        kauth_cred_unref(&cred);
    }else{error=EINVAL;goto done;}
    if(length<0||length>=4096){error=EOVERFLOW;goto done;}
    if(uio_offset(ap->a_uio)<length){size_t amount=MIN((size_t)uio_resid(ap->a_uio),(size_t)(length-uio_offset(ap->a_uio)));error=uiomove(text+uio_offset(ap->a_uio),(int)amount,ap->a_uio);}
done:
    if(target)proc_rele(target);kfree_data(text,4096);return error;
}
static int rd_rt_uevent_write(struct vnop_write_args *ap)
{
    struct rd_rt_node *node=vnode_fsnode(ap->a_vp);
    vfs_context_t ctx=ap->a_context;
    int error=rd_rt_uevent_writer(node,ctx);
    if(error)return error;
    char action[sizeof("change ")+sizeof(uuid_string_t)+1];
    size_t size=(size_t)uio_resid(ap->a_uio);
    if(!size||size>=sizeof(action))return EINVAL;
    uio_t copy=uio_duplicate(ap->a_uio);
    if(!copy)return ENOMEM;
    error=uiomove(action,(int)size,copy);
    uio_free(copy);
    if(error)return error;
    size_t length=action[size-1]=='\n'?size-1:size;
    action[length]=0;
    if(node->key==RD_SYS_NET_UEVENT){
        if(memchr(action,0,length))return EINVAL;
        char *id=strchr(action,' ');
        if(id){
            *id++=0;
            uuid_t parsed;
            if(strlen(id)!=sizeof(uuid_string_t)-1||uuid_parse(id,parsed))return EINVAL;
        }
        if(strcmp(action,"add")&&strcmp(action,"change"))return EINVAL;
        if(!rd_rt_net_live(node))return ENOENT;
        error=rd_linux_net_uevent(node->fs->domain,action,node->ifname,ifnet_index(node->interface),id);
    }else{
        if(length!=6||strcmp(action,"change"))return EINVAL;
        error=rd_linux_uevent_publish(node->fs->domain,"change","/devices/system/cpu/cpu0","cpu");
    }
    if(!error)uio_update(ap->a_uio,size);
    return error;
}
static int rd_rt_node_get(struct rd_rt_mount *fs,enum rd_rt_key key,pid_t pid,uint64_t unique,ifnet_t interface,vnode_t parent,struct componentname *cn,vnode_t *out)
{
    if(key==RD_RT_ROOT&&fs->root){int error=vnode_getwithref(fs->root);if(!error)*out=fs->root;return error;}
    bool cached=rd_rt_static_node(fs,key);
    unsigned slot=cached?rd_rt_static_slot(fs,key):0;
retry:
    if(cached){
        lck_mtx_lock(&fs->nodes_lock);vnode_t vp=fs->sysnodes[slot];uint32_t vid=fs->sysvid[slot];lck_mtx_unlock(&fs->nodes_lock);
        if(vp){
            /* Never hold the index mutex over vnode_get/create/recycle: native
             * reclamation can re-enter this filesystem's reclaim operation. */
            if(!vnode_getwithvid(vp,vid)){*out=vp;return 0;}
            lck_mtx_lock(&fs->nodes_lock);if(fs->sysnodes[slot]==vp&&fs->sysvid[slot]==vid)fs->sysnodes[slot]=NULLVP;lck_mtx_unlock(&fs->nodes_lock);
            goto retry;
        }
    }
    if(unique>(UINT64_MAX>>9)||(key==RD_RT_FD_LINK&&unique>=(1ULL<<39)))return EOVERFLOW;
    struct rd_rt_node *node=kalloc_type(struct rd_rt_node,Z_WAITOK|Z_ZERO);if(!node)return ENOMEM;
    node->fs=fs;node->key=key;node->pid=pid;node->unique=unique;node->ino=(unique<<8)|key;
    node->type=(key==RD_RT_ROOT||key==RD_RT_PROCESS||key==RD_RT_FD_DIR||key==RD_RT_NS_DIR)?VDIR:(key==RD_RT_SELF||key==RD_RT_MOUNTS_LINK||key==RD_RT_FD_LINK||key==RD_RT_EXE)?VLNK:VREG;
    if(!fs->sysfs)for(unsigned i=0;i<sizeof(rd_proc_sys_entries)/sizeof(rd_proc_sys_entries[0]);i++)
        if(rd_proc_sys_entries[i].key==key){node->type=rd_proc_sys_entries[i].file?VREG:VDIR;break;}
    if(fs->sysfs)for(unsigned i=0;i<sizeof(rd_sys_entries)/sizeof(rd_sys_entries[0]);i++)
        if(rd_sys_entries[i].key==key){node->type=rd_sys_entries[i].file?VREG:VDIR;break;}
    node->mode=node->type==VDIR?0555:node->type==VLNK?0777:key==RD_SYS_CPU0_UEVENT?0644:0444;
    if(interface){
        int error=rd_linux_ifname(interface,node->ifname);
        if(!error)error=ifnet_reference(interface);
        if(error){kfree_type(struct rd_rt_node,node);return error;}
        node->interface=interface;
        node->type=key==RD_SYS_NET_INTERFACE?VDIR:
            (key==RD_SYS_NET_ALIAS||key==RD_SYS_NET_SUBSYSTEM)?VLNK:VREG;
        node->mode=node->type==VDIR?0555:node->type==VLNK?0777:key==RD_SYS_NET_UEVENT?0644:0444;
    }
    struct vnode_fsparam args={.vnfs_mp=fs->mp,.vnfs_vtype=node->type,.vnfs_str="rdlinux-runtime",
        .vnfs_dvp=parent,.vnfs_fsnode=node,.vnfs_vops=rd_rt_vnode_ops,.vnfs_markroot=key==RD_RT_ROOT,
        .vnfs_cnp=cn,.vnfs_flags=VNFS_NOCACHE|VNFS_CANTCACHE};
    int error=vnode_create(VNCREATE_FLAVOR,VCREATESIZE,&args,out);
    if(error){if(interface)ifnet_release(interface);kfree_type(struct rd_rt_node,node);return error;}
    if(cached){
        lck_mtx_lock(&fs->nodes_lock);bool publish=fs->sysnodes[slot]==NULLVP;
        if(publish){fs->sysnodes[slot]=*out;fs->sysvid[slot]=vnode_vid(*out);}lck_mtx_unlock(&fs->nodes_lock);
        if(!publish){vnode_recycle(*out);vnode_put(*out);*out=NULLVP;goto retry;}
    }
    return 0;
}
static struct vnodeopv_entry_desc rd_rt_entries[]={
    {&vnop_default_desc,(rd_rt_vop_fn)rd_rt_default},{&vnop_lookup_desc,(rd_rt_vop_fn)rd_rt_lookup},
    {&vnop_open_desc,(rd_rt_vop_fn)rd_rt_open},{&vnop_close_desc,rd_rt_nop},
    {&vnop_getattr_desc,(rd_rt_vop_fn)rd_rt_getattr},{&vnop_read_desc,(rd_rt_vop_fn)rd_rt_read},
    {&vnop_readlink_desc,(rd_rt_vop_fn)rd_rt_readlink},{&vnop_inactive_desc,(rd_rt_vop_fn)rd_rt_inactive},
    {&vnop_readdir_desc,(rd_rt_vop_fn)rd_rt_readdir},
    {&vnop_reclaim_desc,(rd_rt_vop_fn)rd_rt_reclaim},{&vnop_fsync_desc,rd_rt_nop},{NULL,NULL}
};
static struct vnodeopv_desc rd_rt_opv={&rd_rt_vnode_ops,rd_rt_entries};
static struct vnodeopv_desc *rd_rt_opvs[]={&rd_rt_opv,NULL};
static int rd_rt_mount_native(mount_t mp,vnode_t device,user_addr_t data,vfs_context_t ctx)
{
    (void)device;(void)data;
    if(vfs_isupdate(mp))return 0; /* Generic native remount flags only. */
    uint64_t domain=rd_linux_domain_id(vfs_context_proc(ctx));if(!domain)return EPERM;
    struct rd_rt_mount *fs=kalloc_type(struct rd_rt_mount,Z_WAITOK|Z_ZERO);if(!fs)return ENOMEM;
    fs->owner=rd_linux_domain_hold(vfs_context_proc(ctx));
    if(!fs->owner){kfree_type(struct rd_rt_mount,fs);return EPERM;}
    lck_mtx_init(&fs->nodes_lock,&rd_rt_nodes_group,LCK_ATTR_NULL);
    fs->mp=mp;fs->domain=domain;fs->sysfs=!strcmp(mp->mnt_vfsstat.f_fstypename,"rdsysfs");nanotime(&fs->created);
    if(!fs->sysfs)fs->pid_view=rd_pidns_hold(vfs_context_proc(ctx));
    vnode_t root=NULLVP;int error=rd_rt_node_get(fs,RD_RT_ROOT,0,0,NULL,NULLVP,NULL,&root);
    if(error){lck_mtx_destroy(&fs->nodes_lock,&rd_rt_nodes_group);rd_pidns_release(fs->pid_view);rd_linux_domain_release(fs->owner);kfree_type(struct rd_rt_mount,fs);return error;}
    error=vnode_ref(root);if(error){vnode_recycle(root);vnode_put(root);lck_mtx_destroy(&fs->nodes_lock,&rd_rt_nodes_group);rd_pidns_release(fs->pid_view);rd_linux_domain_release(fs->owner);kfree_type(struct rd_rt_mount,fs);return error;}
    fs->root=root;vnode_put(root);vfs_setfsprivate(mp,fs);vfs_getnewfsid(mp);
    strlcpy(mp->mnt_vfsstat.f_mntfromname,fs->sysfs?"sysfs":"proc",sizeof(mp->mnt_vfsstat.f_mntfromname));return 0;
}
static int rd_rt_root(mount_t mp,vnode_t *out,vfs_context_t ctx)
{(void)ctx;struct rd_rt_mount *fs=vfs_fsprivate(mp);return rd_rt_node_get(fs,RD_RT_ROOT,0,0,NULL,NULLVP,NULL,out);}
static int rd_rt_unmount(mount_t mp,int flags,vfs_context_t ctx)
{
    (void)ctx;struct rd_rt_mount *fs=vfs_fsprivate(mp);vnode_t root=fs->root;
    int error=vnode_getwithref(root);if(error)return error;
    error=vflush(mp,root,(flags&MNT_FORCE)?FORCECLOSE:0);
    if(!error&&!(flags&MNT_FORCE)&&vnode_isinuse(root,1))error=EBUSY;
    if(error){vnode_put(root);return error;}
    vnode_rele(root);vnode_recycle(root);vnode_put(root);vfs_setfsprivate(mp,NULL);
    lck_mtx_destroy(&fs->nodes_lock,&rd_rt_nodes_group);rd_pidns_release(fs->pid_view);rd_linux_domain_release(fs->owner);kfree_type(struct rd_rt_mount,fs);return 0;
}
static int rd_rt_statfs(mount_t mp,struct vfs_attr *va,vfs_context_t ctx)
{
    (void)ctx;VFSATTR_RETURN(va,f_bsize,PAGE_SIZE);VFSATTR_RETURN(va,f_iosize,PAGE_SIZE);
    VFSATTR_RETURN(va,f_blocks,0);VFSATTR_RETURN(va,f_bfree,0);VFSATTR_RETURN(va,f_bavail,0);
    VFSATTR_RETURN(va,f_bused,0);VFSATTR_RETURN(va,f_files,0);VFSATTR_RETURN(va,f_ffree,0);
    VFSATTR_RETURN(va,f_fsid,mp->mnt_vfsstat.f_fsid);return 0;
}
static int rd_rt_sync(mount_t mp,int wait,vfs_context_t ctx){(void)mp;(void)wait;(void)ctx;return 0;}
static struct vfsops rd_rt_vfs_ops={.vfs_mount=rd_rt_mount_native,.vfs_root=rd_rt_root,.vfs_unmount=rd_rt_unmount,.vfs_getattr=rd_rt_statfs,.vfs_sync=rd_rt_sync};
static LCK_GRP_DECLARE(rd_rt_group,"rd_linux_runtime");
static LCK_MTX_DECLARE(rd_rt_register_lock,&rd_rt_group);
static vfstable_t rd_rt_tables[2];
static int rd_rt_register(bool sysfs)
{
    lck_mtx_lock(&rd_rt_register_lock);int error=0;
    if(!rd_rt_tables[sysfs]){struct vfs_fsentry entry={.vfe_vfsops=&rd_rt_vfs_ops,.vfe_vopcnt=1,.vfe_opvdescs=rd_rt_opvs,.vfe_flags=VFS_TBLTHREADSAFE|VFS_TBLNOTYPENUM|VFS_TBL64BITREADY|VFS_TBLREADDIR_EXTENDED};
        strlcpy(entry.vfe_fsname,sysfs?"rdsysfs":"rdprocfs",sizeof(entry.vfe_fsname));error=vfs_fsadd(&entry,&rd_rt_tables[sysfs]);}
    lck_mtx_unlock(&rd_rt_register_lock);return error;
}
