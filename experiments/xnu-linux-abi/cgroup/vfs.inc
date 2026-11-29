/* Native cgroup hierarchy VFS. Interface bytes are generated from hierarchy
 * metadata and live native domain memberships, never populated host files. */
static const struct {const char *name;enum rd_cg_kind kind;mode_t mode;} rd_cg_files[]={
    {"cgroup.procs",RD_CG_PROCS,0644},{"cgroup.threads",RD_CG_THREADS,0644},
    {"cgroup.controllers",RD_CG_CONTROLLERS,0444},{"cgroup.subtree_control",RD_CG_SUBTREE,0644},
    {"cgroup.events",RD_CG_EVENTS,0444},{"cgroup.type",RD_CG_TYPE,0444},{"cgroup.stat",RD_CG_STAT,0444},
    {"cpu.stat",RD_CG_CPU_STAT,0444},
    {"pids.max",RD_CG_PIDS_MAX,0644},{"pids.current",RD_CG_PIDS_CURRENT,0444},
    {"pids.peak",RD_CG_PIDS_PEAK,0444},{"pids.events",RD_CG_PIDS_EVENTS,0444},
    {"pids.events.local",RD_CG_PIDS_EVENTS_LOCAL,0444}};
struct rd_cg_mount {
    os_refcnt_t references;
    mount_t mp;
    vnode_t root;
    struct rd_linux_domain *domain;
    struct rd_cg_tree *tree;
    uint64_t epoch;
    struct timespec created;
};
struct rd_cg_node {struct rd_cg_mount *fs;uint64_t group;enum rd_cg_kind kind;};
static int (**rd_cg_ops)(void *);
static struct rd_cg_group *rd_cg_vfs_group(struct rd_cg_tree *tree,uint64_t id)
{for(unsigned i=0;i<RD_CG_CAPACITY;i++)if(tree->groups[i].used&&tree->groups[i].id==id)return &tree->groups[i];return NULL;}
static uint64_t rd_cg_inode(uint64_t id,enum rd_cg_kind kind){return (id<<8)|(kind+1);}
static mode_t rd_cg_mode(struct rd_cg_group *group,enum rd_cg_kind kind)
{
    if(group->attrs[kind].mode_set)return group->attrs[kind].mode;
    if(kind==RD_CG_DIR)return 0755;
    for(unsigned i=0;i<sizeof(rd_cg_files)/sizeof(rd_cg_files[0]);i++)
        if(rd_cg_files[i].kind==kind)return rd_cg_files[i].mode;
    return 0;
}
static bool rd_cg_has_access_locked(struct rd_cg_group *group,enum rd_cg_kind kind,
    kauth_cred_t cred,mode_t required)
{
    if(kauth_cred_issuser(cred))return true;
    const struct rd_cg_attrs *attrs=&group->attrs[kind];
    if(kauth_cred_getuid(cred)!=attrs->uid){
        int member=0;
        if(kauth_cred_ismember_gid(cred,attrs->gid,&member))return false;
        required>>=member?3:6;
    }
    return (rd_cg_mode(group,kind)&required)==required;
}
static int rd_cg_access(struct rd_cg_mount *fs,vfs_context_t ctx,bool write)
{
    proc_t p=vfs_context_proc(ctx);
    if(rd_linux_domain_id(p)==fs->domain->identity)return 0;
    if(!write&&!(os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)&&!suser(vfs_context_ucred(ctx),NULL))return 0;
    return EACCES;
}
static bool rd_cg_pids_available(struct rd_cg_tree *tree,const struct rd_cg_group *group)
{
    return !group->id||tree->groups[group->parent].pids_subtree;
}
static bool rd_cg_file_present(struct rd_cg_tree *tree,const struct rd_cg_group *group,enum rd_cg_kind kind)
{
    return kind<RD_CG_PIDS_MAX||(group->id&&rd_cg_pids_available(tree,group));
}
/* Vnode fileglobs can reach reclaim after a forced unmount. Each
 * vnode keeps both the mount private data and its domain tree alive. */
static void rd_cg_mount_release(struct rd_cg_mount *fs)
{
    if (os_ref_release(&fs->references) == 0) {
        rd_linux_domain_release(fs->domain);
        kfree_type(struct rd_cg_mount, fs);
    }
}

static int rd_cg_node_get(struct rd_cg_mount *fs,uint64_t id,enum rd_cg_kind kind,vnode_t parent,struct componentname *cn,vnode_t *out)
{
    *out=NULLVP;
    if(fs->root&&!id&&kind==RD_CG_DIR){int error=vnode_getwithref(fs->root);if(!error)*out=fs->root;return error;}
    struct rd_cg_node *node=kalloc_type(struct rd_cg_node,Z_WAITOK|Z_ZERO);if(!node)return ENOMEM;
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,id);
    if(!group||group->removed||!rd_cg_file_present(fs->tree,group,kind)){
        lck_mtx_unlock(&fs->tree->lock);kfree_type(struct rd_cg_node,node);return ENOENT;}
    unsigned slot=(unsigned)(group-fs->tree->groups);group->references++;lck_mtx_unlock(&fs->tree->lock);
    os_ref_retain(&fs->references);
    *node=(struct rd_cg_node){fs,id,kind};
    struct vnode_fsparam args={.vnfs_mp=fs->mp,.vnfs_vtype=kind==RD_CG_DIR?VDIR:VREG,.vnfs_str="rdlinux-cgroup",
        .vnfs_dvp=parent,.vnfs_fsnode=node,.vnfs_vops=rd_cg_ops,.vnfs_markroot=!id&&kind==RD_CG_DIR,
        .vnfs_cnp=cn,.vnfs_flags=VNFS_NOCACHE|VNFS_CANTCACHE};
    int error=vnode_create(VNCREATE_FLAVOR,VCREATESIZE,&args,out);
    if(error){
        lck_mtx_lock(&fs->tree->lock);
        rd_cg_drop_locked(fs->tree,slot);
        lck_mtx_unlock(&fs->tree->lock);
        kfree_type(struct rd_cg_node,node);
        rd_cg_mount_release(fs);
    }
    return error;
}
static int rd_cg_reclaim(struct vnop_reclaim_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);
    struct rd_cg_mount *fs=node->fs;
    struct rd_cg_tree *tree=fs->tree;
    lck_mtx_lock(&tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(tree,node->group);assert(group);
    rd_cg_drop_locked(tree,(unsigned)(group-tree->groups));lck_mtx_unlock(&tree->lock);
    vnode_clearfsnode(ap->a_vp);
    kfree_type(struct rd_cg_node,node);
    rd_cg_mount_release(fs);
    return 0;
}
static int rd_cg_inactive(struct vnop_inactive_args *ap)
{if(!vnode_isvroot(ap->a_vp))vnode_recycle(ap->a_vp);return 0;}
static int rd_cg_open(struct vnop_open_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);
    bool writing=ap->a_mode&FWRITE;
    int error=rd_cg_access(node->fs,ap->a_context,writing);
    if(error||!writing)return error;
    struct rd_cg_tree *tree=node->fs->tree;
    lck_mtx_lock(&tree->lock);
    struct rd_cg_group *group=rd_cg_vfs_group(tree,node->group);
    if(!group||group->removed)error=ENODEV;
    else if(!rd_cg_has_access_locked(group,node->kind,vfs_context_ucred(ap->a_context),S_IWUSR))error=EACCES;
    lck_mtx_unlock(&tree->lock);
    return error;
}
static int rd_cg_getattr(struct vnop_getattr_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);struct rd_cg_mount *fs=node->fs;struct vnode_attr *va=ap->a_vap;
    int error=rd_cg_access(fs,ap->a_context,false);if(error)return error;
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
    if(!group){lck_mtx_unlock(&fs->tree->lock);return ENOENT;}
    mode_t mode=rd_cg_mode(group,node->kind);
    uid_t uid=group->attrs[node->kind].uid;gid_t gid=group->attrs[node->kind].gid;
    lck_mtx_unlock(&fs->tree->lock);
    VATTR_RETURN(va,va_type,node->kind==RD_CG_DIR?VDIR:VREG);VATTR_RETURN(va,va_mode,mode);
    VATTR_RETURN(va,va_uid,uid);VATTR_RETURN(va,va_gid,gid);VATTR_RETURN(va,va_fileid,rd_cg_inode(node->group,node->kind));
    VATTR_RETURN(va,va_nlink,node->kind==RD_CG_DIR?2:1);VATTR_RETURN(va,va_fsid,fs->mp->mnt_vfsstat.f_fsid.val[0]);
    VATTR_RETURN(va,va_rdev,0);VATTR_RETURN(va,va_data_size,0);VATTR_RETURN(va,va_data_alloc,0);VATTR_RETURN(va,va_iosize,PAGE_SIZE);
    VATTR_RETURN(va,va_create_time,fs->created);VATTR_RETURN(va,va_modify_time,fs->created);VATTR_RETURN(va,va_access_time,fs->created);VATTR_RETURN(va,va_change_time,fs->created);
    VATTR_RETURN(va,va_flags,0);VATTR_RETURN(va,va_gen,0);VATTR_RETURN(va,va_acl,NULL);return 0;
}
bool rd_linux_cap_authorize(kauth_cred_t,unsigned);
static int rd_cg_setattr(struct vnop_setattr_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);
    struct rd_cg_mount *fs=node->fs;
    struct vnode_attr *va=ap->a_vap,allowed={};
    int error=rd_cg_access(fs,ap->a_context,true);
    if(error)return error;
    if(vfs_isrdonly(fs->mp))return EROFS;
    VATTR_SET_ACTIVE(&allowed,va_uid);
    VATTR_SET_ACTIVE(&allowed,va_gid);
    VATTR_SET_ACTIVE(&allowed,va_mode);
    bool truncate=VATTR_IS_ACTIVE(va,va_data_size);
    /* Opening an existing kernfs-style control with O_TRUNC does not
     * reset the setting generated by its read callback. */
    if(truncate&&node->kind!=RD_CG_DIR&&!va->va_data_size)VATTR_SET_ACTIVE(&allowed,va_data_size);
    if(va->va_active&~allowed.va_active)return ENOTSUP;
    lck_mtx_lock(&fs->tree->lock);
    struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
    if(!group||group->removed||!rd_cg_file_present(fs->tree,group,node->kind))error=ENODEV;
    else{
        struct rd_cg_attrs *attrs=&group->attrs[node->kind];
        kauth_cred_t cred=vfs_context_ucred(ap->a_context);
        bool privileged=kauth_cred_issuser(cred);
        bool owner=kauth_cred_getuid(cred)==attrs->uid;
        bool change_uid=VATTR_IS_ACTIVE(va,va_uid)&&va->va_uid!=attrs->uid;
        bool change_gid=VATTR_IS_ACTIVE(va,va_gid)&&va->va_gid!=attrs->gid;
        bool change_mode=VATTR_IS_ACTIVE(va,va_mode)&&(va->va_mode&0777)!=rd_cg_mode(group,node->kind);
        bool can_chown=privileged||rd_linux_cap_authorize(cred,1U);
        if(truncate&&!rd_cg_has_access_locked(group,node->kind,cred,S_IWUSR))error=EACCES;
        if(change_mode&&!privileged&&!owner)error=EPERM;
        if(change_uid&&!can_chown)error=EPERM;
        if(change_gid&&!can_chown){
            int member=0;
            if(!owner||kauth_cred_ismember_gid(cred,va->va_gid,&member)||!member)error=EPERM;
        }
        if(!error){
            if(truncate)VATTR_SET_SUPPORTED(va,va_data_size);
            if(VATTR_IS_ACTIVE(va,va_uid)){attrs->uid=va->va_uid;VATTR_SET_SUPPORTED(va,va_uid);}
            if(VATTR_IS_ACTIVE(va,va_gid)){attrs->gid=va->va_gid;VATTR_SET_SUPPORTED(va,va_gid);}
            if(VATTR_IS_ACTIVE(va,va_mode)){
                attrs->mode=va->va_mode&0777;attrs->mode_set=true;VATTR_SET_SUPPORTED(va,va_mode);
            }
        }
    }
    lck_mtx_unlock(&fs->tree->lock);
    return error;
}

/* Migration requires write permission at both the destination and common
 * ancestor. The hierarchy mutex keeps those permissions and ancestry stable
 * across native membership publication. */
static int rd_cg_may_move_locked(struct rd_cg_tree *tree,struct rd_cg_group *target,proc_t task,kauth_cred_t cred)
{
    if(!rd_cg_has_access_locked(target,RD_CG_PROCS,cred,S_IWUSR))return EACCES;
    unsigned ancestor=(unsigned)rd_cg_process_group(task);
    if(ancestor>=RD_CG_CAPACITY||!tree->groups[ancestor].used)return ESRCH;
    for(;;){
        for(unsigned slot=(unsigned)(target-tree->groups);;slot=(unsigned)tree->groups[slot].parent){
            if(slot==ancestor)
                return rd_cg_has_access_locked(&tree->groups[ancestor],RD_CG_PROCS,cred,S_IWUSR)?0:EACCES;
            if(!slot)break;
        }
        ancestor=(unsigned)tree->groups[ancestor].parent;
    }
}
static int rd_cg_lookup(struct vnop_lookup_args *ap)
{
    *ap->a_vpp=NULLVP;struct rd_cg_node *node=vnode_fsnode(ap->a_dvp);struct rd_cg_mount *fs=node->fs;
    if(node->kind!=RD_CG_DIR)return ENOTDIR;int error=rd_cg_access(fs,ap->a_context,false);if(error)return error;
    if(rd_rt_name(ap->a_cnp,".")){error=vnode_get(ap->a_dvp);if(!error)*ap->a_vpp=ap->a_dvp;return error;}
    uint64_t id=0;enum rd_cg_kind kind=RD_CG_DIR;bool found=false;
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
    if(!group||group->removed){lck_mtx_unlock(&fs->tree->lock);return ENOENT;}
    unsigned slot=(unsigned)(group-fs->tree->groups);
    if(rd_rt_name(ap->a_cnp,"..")){id=fs->tree->groups[group->parent].id;found=true;}
    else{
        for(unsigned i=0;i<sizeof(rd_cg_files)/sizeof(rd_cg_files[0]);i++)
            if(rd_rt_name(ap->a_cnp,rd_cg_files[i].name)&&rd_cg_file_present(fs->tree,group,rd_cg_files[i].kind)){
                id=node->group;kind=rd_cg_files[i].kind;found=true;break;}
        if(!found)for(unsigned i=1;i<RD_CG_CAPACITY;i++){struct rd_cg_group *child=&fs->tree->groups[i];
            if(child->used&&!child->removed&&child->parent==slot&&rd_rt_name(ap->a_cnp,child->name)){id=child->id;found=true;break;}}
    }
    lck_mtx_unlock(&fs->tree->lock);
    if(!found){
        ap->a_cnp->cn_flags&=~MAKEENTRY;
        return ap->a_cnp->cn_nameiop==CREATE?EJUSTRETURN:ENOENT;
    }
    return rd_cg_node_get(fs,id,kind,ap->a_dvp,ap->a_cnp,ap->a_vpp);
}
static int rd_cg_read(struct vnop_read_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);struct rd_cg_mount *fs=node->fs;
    int error=rd_cg_access(fs,ap->a_context,false);if(error)return error;if(node->kind==RD_CG_DIR)return EISDIR;
    if(uio_offset(ap->a_uio)<0)return EINVAL;
    if(node->kind==RD_CG_THREADS)return ENOTSUP;
    size_t capacity=node->kind==RD_CG_PROCS?131072:256;char *text=kalloc_data(capacity,Z_WAITOK|Z_ZERO);if(!text)return ENOMEM;
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
    if(!group||group->removed||!rd_cg_file_present(fs->tree,group,node->kind))error=ENODEV;
    else if(node->kind==RD_CG_PROCS){bool populated;error=rd_cg_members(fs->domain,vfs_context_proc(ap->a_context),node->group,false,text,capacity,&populated);}
    else if(node->kind==RD_CG_CONTROLLERS&&rd_cg_pids_available(fs->tree,group))strlcpy(text,"pids\n",capacity);
    else if(node->kind==RD_CG_SUBTREE&&group->pids_subtree)strlcpy(text,"pids\n",capacity);
    else if(node->kind==RD_CG_PIDS_MAX){
        if(group->pids_limit==RD_CG_PIDS_UNLIMITED)strlcpy(text,"max\n",capacity);
        else snprintf(text,capacity,"%llu\n",(unsigned long long)group->pids_limit);
    }
    else if(node->kind==RD_CG_PIDS_CURRENT)snprintf(text,capacity,"%llu\n",(unsigned long long)group->pids_current);
    else if(node->kind==RD_CG_PIDS_PEAK)snprintf(text,capacity,"%llu\n",(unsigned long long)group->pids_peak);
    else if(node->kind==RD_CG_PIDS_EVENTS)snprintf(text,capacity,"max %llu\n",(unsigned long long)group->pids_events);
    else if(node->kind==RD_CG_PIDS_EVENTS_LOCAL)snprintf(text,capacity,"max %llu\n",(unsigned long long)group->pids_events_local);
    else if(node->kind==RD_CG_TYPE)strlcpy(text,"domain\n",capacity);
    else if(node->kind==RD_CG_EVENTS){bool populated;error=rd_cg_members(fs->domain,PROC_NULL,node->group,true,NULL,0,&populated);
        if(!error)snprintf(text,capacity,"populated %u\nfrozen 0\n",populated?1:0);}
    else if(node->kind==RD_CG_CPU_STAT)error=rd_cg_cpu_stat(fs->domain,group,text,capacity);
    else if(node->kind==RD_CG_STAT){unsigned descendants=0,dying=0,ancestor=(unsigned)(group-fs->tree->groups);
        for(unsigned i=1;i<RD_CG_CAPACITY;i++)if(fs->tree->groups[i].used&&i!=ancestor){unsigned parent=(unsigned)fs->tree->groups[i].parent;
            for(unsigned depth=0;depth<RD_CG_CAPACITY;depth++){if(parent==ancestor){if(fs->tree->groups[i].removed)dying++;else descendants++;break;}
                if(!parent||parent>=RD_CG_CAPACITY)break;parent=(unsigned)fs->tree->groups[parent].parent;}}
        snprintf(text,capacity,"nr_descendants %u\nnr_dying_descendants %u\n",descendants,dying);}
    lck_mtx_unlock(&fs->tree->lock);
    if(!error){size_t length=strlen(text);off_t offset=uio_offset(ap->a_uio);if((uint64_t)offset<length){size_t bytes=MIN(length-(size_t)offset,(size_t)uio_resid(ap->a_uio));error=uiomove(text+offset,(int)bytes,ap->a_uio);}}
    kfree_data(text,capacity);return error;
}
static int rd_cg_write_control(struct rd_cg_mount *fs,struct rd_cg_node *node,
    kauth_cred_t cred,char *text)
{
    struct rd_cg_tree *tree=fs->tree;
    struct rd_cg_group *group=rd_cg_vfs_group(tree,node->group);
    if(!group||group->removed||!rd_cg_file_present(tree,group,node->kind))return ENODEV;
    if(!rd_cg_has_access_locked(group,node->kind,cred,S_IWUSR))return EACCES;
    if(node->kind==RD_CG_PIDS_MAX){
        uint64_t limit=RD_CG_PIDS_UNLIMITED;
        if(strcmp(text,"max")){
            if(!*text)return EINVAL;
            limit=0;
            for(;*text;text++){
                if(*text<'0'||*text>'9')return EINVAL;
                limit=limit*10+(unsigned)(*text-'0');
                if(limit>4194304)return EINVAL;
            }
        }
        group->pids_limit=limit;return 0;
    }
    bool enabled=group->pids_subtree;
    for(char *token; (token=strsep(&text," \t\r\n"));){
        if(!*token)continue;
        if(!strcmp(token,"+pids"))enabled=true;
        else if(!strcmp(token,"-pids"))enabled=false;
        else return EINVAL;
    }
    if(enabled==group->pids_subtree)return 0;
    if(enabled&&!rd_cg_pids_available(tree,group))return ENOENT;
    unsigned slot=(unsigned)(group-tree->groups);
    if(enabled&&slot){
        bool populated;
        int error=rd_cg_members(fs->domain,PROC_NULL,node->group,false,NULL,0,&populated);
        if(error)return error;
        if(populated)return EBUSY;
    }
    for(unsigned i=1;i<RD_CG_CAPACITY;i++){
        struct rd_cg_group *child=&tree->groups[i];
        if(child->used&&!child->removed&&child->parent==slot&&!enabled&&child->pids_subtree)return EBUSY;
    }
    for(unsigned i=1;i<RD_CG_CAPACITY;i++){
        struct rd_cg_group *child=&tree->groups[i];
        if(child->used&&!child->removed&&child->parent==slot){
            child->pids_limit=RD_CG_PIDS_UNLIMITED;child->pids_peak=child->pids_current;
            child->pids_events=child->pids_events_local=0;
        }
    }
    group->pids_subtree=enabled;return 0;
}
static int rd_cg_write(struct vnop_write_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);struct rd_cg_mount *fs=node->fs;
    int error=rd_cg_access(fs,ap->a_context,true);if(error)return error;if(vfs_isrdonly(fs->mp))return EROFS;
    kauth_cred_t cred=vfs_context_ucred(ap->a_context);
    if(node->kind==RD_CG_THREADS)return ENOTSUP;
    if(node->kind!=RD_CG_PROCS&&node->kind!=RD_CG_SUBTREE&&node->kind!=RD_CG_PIDS_MAX)return EACCES;
    user_ssize_t amount=uio_resid(ap->a_uio);if(amount<0||amount>31)return EINVAL;if(!amount)return 0;
    char text[32]={};uio_t snapshot=uio_duplicate(ap->a_uio);if(!snapshot)return ENOMEM;
    error=uiomove(text,(int)amount,snapshot);uio_free(snapshot);if(error)return error;
    if(node->kind!=RD_CG_PROCS){
        if(memchr(text,0,(size_t)amount))return EINVAL;
        char *value=text;
        while(*value&&strchr(" \t\r\n",*value))value++;
        size_t length=strlen(value);
        while(length&&strchr(" \t\r\n",value[length-1]))value[--length]=0;
        lck_mtx_lock(&fs->tree->lock);
        error=rd_cg_write_control(fs,node,cred,value);
        lck_mtx_unlock(&fs->tree->lock);if(error)return error;
    }
    else{
        unsigned at=0;while(at<(unsigned)amount&&(text[at]==' '||text[at]=='\t'||text[at]=='\n'))at++;
        uint64_t pid=0;bool digits=false;
        while(at<(unsigned)amount&&text[at]>='0'&&text[at]<='9'){digits=true;pid=pid*10+(unsigned)(text[at++]-'0');if(pid>INT32_MAX)return EINVAL;}
        while(at<(unsigned)amount&&(text[at]==' '||text[at]=='\t'||text[at]=='\n'))at++;
        if(!digits||at!=(unsigned)amount)return EINVAL;
        proc_t writer=vfs_context_proc(ap->a_context),target=pid?rd_linux_pid_resolve(writer,(pid_t)pid):proc_find(proc_getpid(writer));
        if(!target)return ESRCH;
        lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
        bool changed=false;
        error=(!group||group->removed)?ENODEV:rd_cg_may_move_locked(fs->tree,group,target,cred);
        if(!error)error=rd_cg_attach(fs->domain,target,node->group,&changed);
        lck_mtx_unlock(&fs->tree->lock);proc_rele(target);if(error)return error;
        rd_cg_membership_notify(fs->domain,changed);
    }
    user_size_t left=(user_size_t)amount;
    while(left){uio_update(ap->a_uio,0);user_size_t bytes=MIN(left,uio_curriovlen(ap->a_uio));if(!bytes)return EINVAL;uio_update(ap->a_uio,bytes);left-=bytes;}
    return 0;
}
static int rd_cg_mkdir(struct vnop_mkdir_args *ap)
{
    *ap->a_vpp=NULLVP;struct rd_cg_node *parent=vnode_fsnode(ap->a_dvp);struct rd_cg_mount *fs=parent->fs;
    int error=rd_cg_access(fs,ap->a_context,true);if(error)return error;if(vfs_isrdonly(fs->mp))return EROFS;
    if(parent->kind!=RD_CG_DIR)return ENOTDIR;if(!ap->a_cnp->cn_namelen||ap->a_cnp->cn_namelen>255)return ENAMETOOLONG;
    kauth_cred_t cred=vfs_context_ucred(ap->a_context);
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *above=rd_cg_vfs_group(fs->tree,parent->group),*selected=NULL;
    if(!above||above->removed)error=ENOENT;
    else if(!rd_cg_has_access_locked(above,RD_CG_DIR,cred,S_IWUSR|S_IXUSR))error=EACCES;
    else{
        unsigned ancestor=(unsigned)(above-fs->tree->groups);
        for(unsigned i=1;i<RD_CG_CAPACITY;i++){struct rd_cg_group *group=&fs->tree->groups[i];
            if(group->used&&!group->removed&&group->parent==ancestor&&rd_rt_name(ap->a_cnp,group->name)){error=EEXIST;break;}
            if(!group->used&&!selected)selected=group;}
        if(!error&&!selected)error=ENOSPC;
        if(!error&&fs->tree->next_id>(UINT64_MAX>>8))error=EOVERFLOW;
        if(!error){*selected=(struct rd_cg_group){.used=true,.id=fs->tree->next_id++,.parent=ancestor,.pids_limit=RD_CG_PIDS_UNLIMITED};
            for(unsigned i=0;i<RD_CG_KIND_COUNT;i++){
                selected->attrs[i].uid=kauth_cred_getuid(cred);
                selected->attrs[i].gid=kauth_cred_getgid(cred);
            }
            if(VATTR_IS_ACTIVE(ap->a_vap,va_mode)){
                selected->attrs[RD_CG_DIR].mode=ap->a_vap->va_mode&0777;
                selected->attrs[RD_CG_DIR].mode_set=true;
            }
            memcpy(selected->name,ap->a_cnp->cn_nameptr,ap->a_cnp->cn_namelen);above->references++;}
    }
    uint64_t id=selected&&!error?selected->id:0;lck_mtx_unlock(&fs->tree->lock);if(error)return error;
    error=rd_cg_node_get(fs,id,RD_CG_DIR,ap->a_dvp,ap->a_cnp,ap->a_vpp);
    if(error){lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *failed=rd_cg_vfs_group(fs->tree,id);
        if(failed&&!failed->references){unsigned ancestor=(unsigned)failed->parent;memset(failed,0,sizeof(*failed));rd_cg_drop_locked(fs->tree,ancestor);}
        lck_mtx_unlock(&fs->tree->lock);}
    return error;
}
static int rd_cg_rmdir(struct vnop_rmdir_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);struct rd_cg_mount *fs=node->fs;
    int error=rd_cg_access(fs,ap->a_context,true);if(error)return error;if(vfs_isrdonly(fs->mp))return EROFS;
    if(node->kind!=RD_CG_DIR||!node->group)return EBUSY;
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
    if(!group||group->removed)error=ENOENT;
    else if(!rd_cg_has_access_locked(&fs->tree->groups[group->parent],RD_CG_DIR,
        vfs_context_ucred(ap->a_context),S_IWUSR|S_IXUSR))error=EACCES;
    else{
        unsigned slot=(unsigned)(group-fs->tree->groups);bool populated=false;
        error=rd_cg_members(fs->domain,PROC_NULL,node->group,false,NULL,0,&populated);if(!error&&populated)error=EBUSY;
        for(unsigned i=1;!error&&i<RD_CG_CAPACITY;i++)if(fs->tree->groups[i].used&&!fs->tree->groups[i].removed&&fs->tree->groups[i].parent==slot)error=EBUSY;
        if(!error)group->removed=true; /* the vnode holds its final metadata ref */
    }
    lck_mtx_unlock(&fs->tree->lock);if(!error){rd_cg_membership_notify(fs->domain,true);cache_purge(ap->a_vp);vnode_recycle(ap->a_vp);}return error;
}
static int rd_cg_readdir(struct vnop_readdir_args *ap)
{
    struct rd_cg_node *node=vnode_fsnode(ap->a_vp);struct rd_cg_mount *fs=node->fs;
    int error=rd_cg_access(fs,ap->a_context,false);if(error)return error;if(node->kind!=RD_CG_DIR)return ENOTDIR;
    if(!(ap->a_flags&VNODE_READDIR_EXTENDED))return ENOTSUP;if(uio_offset(ap->a_uio)<0)return EINVAL;
    int count=0;unsigned files=sizeof(rd_cg_files)/sizeof(rd_cg_files[0]);
    /* Snapshot one entry at a time. Never hold hierarchy locks across a
     * userspace copy, which can fault and re-enter vnode reclamation. */
    uint64_t offset=(uint64_t)uio_offset(ap->a_uio);
    for(unsigned cursor=0;cursor<RD_CG_CAPACITY+files+2;cursor++){
        char name[256]={};uint64_t inode=0,cookie=0;unsigned type=DT_REG;
        lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
        if(!group||group->removed){lck_mtx_unlock(&fs->tree->lock);error=ENOENT;break;}
        unsigned ancestor=(unsigned)(group-fs->tree->groups);
        if(cursor<2){strlcpy(name,cursor?"..":".",sizeof(name));type=DT_DIR;cookie=cursor+1;
            inode=rd_cg_inode(cursor?fs->tree->groups[group->parent].id:node->group,RD_CG_DIR);}
        else if(cursor<files+2){unsigned index=cursor-2;
            if(rd_cg_file_present(fs->tree,group,rd_cg_files[index].kind)){
                strlcpy(name,rd_cg_files[index].name,sizeof(name));
                inode=rd_cg_inode(node->group,rd_cg_files[index].kind);cookie=cursor+1;}}
        else{unsigned slot=cursor-files-2;struct rd_cg_group *child=&fs->tree->groups[slot];
            if(slot&&child->used&&!child->removed&&child->parent==ancestor){
                strlcpy(name,child->name,sizeof(name));type=DT_DIR;inode=rd_cg_inode(child->id,RD_CG_DIR);cookie=slot+files+3;}}
        lck_mtx_unlock(&fs->tree->lock);
        if(*name&&offset<cookie){error=rd_rt_dirent(ap->a_uio,name,inode,type,cookie,&count);if(error)break;}
    }
    if(!error&&ap->a_eofflag)*ap->a_eofflag=1;
    if(ap->a_numdirent)*ap->a_numdirent=count;return error==ERANGE&&count?0:error;
}
static struct vnodeopv_entry_desc rd_cg_entries[]={
    {&vnop_default_desc,rd_rt_default},{&vnop_lookup_desc,(rd_rt_vop_fn)rd_cg_lookup},
    {&vnop_open_desc,(rd_rt_vop_fn)rd_cg_open},{&vnop_close_desc,rd_rt_nop},
    {&vnop_getattr_desc,(rd_rt_vop_fn)rd_cg_getattr},{&vnop_read_desc,(rd_rt_vop_fn)rd_cg_read},
    {&vnop_setattr_desc,(rd_rt_vop_fn)rd_cg_setattr},
    {&vnop_write_desc,(rd_rt_vop_fn)rd_cg_write},{&vnop_mkdir_desc,(rd_rt_vop_fn)rd_cg_mkdir},
    {&vnop_rmdir_desc,(rd_rt_vop_fn)rd_cg_rmdir},{&vnop_readdir_desc,(rd_rt_vop_fn)rd_cg_readdir},
    {&vnop_inactive_desc,(rd_rt_vop_fn)rd_cg_inactive},{&vnop_reclaim_desc,(rd_rt_vop_fn)rd_cg_reclaim},
    {&vnop_fsync_desc,rd_rt_nop},{NULL,NULL}};
static struct vnodeopv_desc rd_cg_opv={&rd_cg_ops,rd_cg_entries};
static struct vnodeopv_desc *rd_cg_opvs[]={&rd_cg_opv,NULL};
static int rd_cg_mount_native(mount_t mp,vnode_t device,user_addr_t data,vfs_context_t ctx)
{
    (void)device;(void)data;if(vfs_isupdate(mp))return 0;
    struct rd_linux_domain *domain=rd_linux_domain_hold(vfs_context_proc(ctx));if(!domain)return EPERM;
    struct rd_cg_tree *tree=rd_cg_tree_get(domain);if(!tree){rd_linux_domain_release(domain);return ENOMEM;}
    struct rd_cg_mount *fs=kalloc_type(struct rd_cg_mount,Z_WAITOK|Z_ZERO);if(!fs){rd_linux_domain_release(domain);return ENOMEM;}
    os_ref_init(&fs->references,NULL);
    fs->mp=mp;fs->domain=domain;fs->tree=tree;nanotime(&fs->created);vnode_t root=NULLVP;
    int error=rd_cg_node_get(fs,0,RD_CG_DIR,NULLVP,NULL,&root);
    if(!error){error=vnode_ref(root);if(error)vnode_recycle(root);}
    if(error){if(root)vnode_put(root);rd_cg_mount_release(fs);return error;}
    lck_mtx_lock(&tree->lock);if(!tree->mounts)tree->mount_epoch++;tree->mounts++;fs->epoch=tree->mount_epoch;lck_mtx_unlock(&tree->lock);
    fs->root=root;vnode_put(root);vfs_setfsprivate(mp,fs);vfs_getnewfsid(mp);strlcpy(mp->mnt_vfsstat.f_mntfromname,"cgroup2",sizeof(mp->mnt_vfsstat.f_mntfromname));return 0;
}
static int rd_cg_root(mount_t mp,vnode_t *out,vfs_context_t ctx)
{(void)ctx;return rd_cg_node_get(vfs_fsprivate(mp),0,RD_CG_DIR,NULLVP,NULL,out);}
static int rd_cg_unmount(mount_t mp,int flags,vfs_context_t ctx)
{
    (void)ctx;struct rd_cg_mount *fs=vfs_fsprivate(mp);vnode_t root=fs->root;int error=vnode_getwithref(root);if(error)return error;
    error=vflush(mp,root,(flags&MNT_FORCE)?FORCECLOSE:0);if(!error&&!(flags&MNT_FORCE)&&vnode_isinuse(root,1))error=EBUSY;
    if(error){vnode_put(root);return error;}
    vnode_rele(root);vnode_recycle(root);vnode_put(root);vfs_setfsprivate(mp,NULL);
    lck_mtx_lock(&fs->tree->lock);assert(fs->tree->mounts);fs->tree->mounts--;bool last=fs->tree->mounts==0;lck_mtx_unlock(&fs->tree->lock);
#ifdef RDXNU_CGROUP_INOTIFY
    if(last)rd_linux_inotify_cgroup_unmount(fs->domain,fs->epoch);
#else
    (void)last;
#endif
    rd_cg_mount_release(fs);return 0;
}
static struct vfsops rd_cg_vfs_ops={.vfs_mount=rd_cg_mount_native,.vfs_root=rd_cg_root,.vfs_unmount=rd_cg_unmount,.vfs_getattr=rd_rt_statfs,.vfs_sync=rd_rt_sync};
static vfstable_t rd_cg_table;
static int rd_cg_register(void)
{
    int error=0;lck_mtx_lock(&rd_rt_register_lock);
    if(!rd_cg_table){struct vfs_fsentry entry={.vfe_vfsops=&rd_cg_vfs_ops,.vfe_vopcnt=1,.vfe_opvdescs=rd_cg_opvs,
        .vfe_flags=VFS_TBLTHREADSAFE|VFS_TBLNOTYPENUM|VFS_TBL64BITREADY|VFS_TBLREADDIR_EXTENDED};
        strlcpy(entry.vfe_fsname,"rdcgroup",sizeof(entry.vfe_fsname));error=vfs_fsadd(&entry,&rd_cg_table);}
    lck_mtx_unlock(&rd_rt_register_lock);return error;
}

#ifdef RDXNU_CGROUP_INOTIFY
int rd_linux_inotify_cgroup_snapshot(vnode_t vp,struct rd_linux_domain **domain,uint64_t *id,uint64_t *epoch,uint64_t *generation,vfs_context_t ctx)
{
    if(strcmp(vnode_mount(vp)->mnt_vfsstat.f_fstypename,"rdcgroup"))return ENOTSUP;
    struct rd_cg_node *node=vnode_fsnode(vp);if(!node||node->kind!=RD_CG_EVENTS)return ENOTSUP;
    struct rd_cg_mount *fs=node->fs;int error=rd_cg_access(fs,ctx,false);if(error)return error;
    error=vnode_authorize(vp,NULLVP,KAUTH_VNODE_READ_DATA,ctx);if(error)return error;
    lck_mtx_lock(&fs->tree->lock);struct rd_cg_group *group=rd_cg_vfs_group(fs->tree,node->group);
    if(!group||group->removed)error=ENOENT;
    else{*id=node->group;*epoch=fs->epoch;*generation=group->event_generation;*domain=fs->domain;os_ref_retain(&fs->domain->references);}
    lck_mtx_unlock(&fs->tree->lock);return error;
}
#endif
