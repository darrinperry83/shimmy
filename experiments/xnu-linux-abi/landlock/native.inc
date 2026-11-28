/* Landlock ABI 1 uses native file descriptions for rulesets and retained
 * vnodes for rule anchors. Domains are immutable snapshots of those rules. */
#include <sys/rdxnu_landlock_policy.h>

enum { RD_LL_MAX_RULES=128, RD_LL_MAX_LAYERS=16 };
static LCK_GRP_DECLARE(rd_ll_group, "rdxnu-landlock");

struct rd_ll_rule {
    vnode_t anchor;
    uint32_t vid;
    uint32_t access;
    bool directory;
};

struct rd_ll_ruleset {
    os_refcnt_t refs;
    lck_mtx_t lock;
    uint32_t handled;
    unsigned count;
    struct rd_ll_rule rules[RD_LL_MAX_RULES];
};

struct rd_landlock_layer {
    os_refcnt_t refs;
    struct rd_landlock_layer *previous;
    struct rd_ll_ruleset *set;
    unsigned depth, count;
};

static void
rd_ll_ruleset_release(struct rd_ll_ruleset *set)
{
    if (os_ref_release(&set->refs)) return;
    for (unsigned i=0; i<set->count; i++) vnode_rele(set->rules[i].anchor);
    lck_mtx_destroy(&set->lock, &rd_ll_group);
    kfree_type(struct rd_ll_ruleset, set);
}

void
rd_landlock_cleanup(struct uthread *thread)
{
    struct rd_landlock_layer *layer=thread->rd_linux_landlock;
    thread->rd_linux_landlock=NULL;
    while (layer && !os_ref_release(&layer->refs)) {
        struct rd_landlock_layer *previous=layer->previous;
        rd_ll_ruleset_release(layer->set);
        kfree_type(struct rd_landlock_layer, layer);
        layer=previous;
    }
}

void
rd_landlock_inherit(struct uthread *source, struct uthread *target)
{
    if (source==target || !source->rd_linux_landlock) return;
    assert(!target->rd_linux_landlock);
    os_ref_retain(&source->rd_linux_landlock->refs);
    target->rd_linux_landlock=source->rd_linux_landlock;
}

bool
rd_landlock_active(void)
{
    struct uthread *thread=current_uthread();
    return thread && thread->rd_linux_landlock;
}

int
rd_landlock_check(vnode_t object, vnode_t directory, uint32_t access, vfs_context_t ctx)
{
    if (!rd_landlock_active() || !access) return 0;
    /* Directory lookups have a unique parent chain. File lookups start
     * at the caller's actual directory entry, even for hard-linked files. */
    if (object && vnode_isdir(object)) directory=object;
    for (const struct rd_landlock_layer *layer=current_uthread()->rd_linux_landlock;
        layer; layer=layer->previous) {
        const struct rd_ll_ruleset *set=layer->set;
        uint32_t remaining=set->handled & access;
        for (unsigned i=0; i<layer->count && remaining; i++) {
            const struct rd_ll_rule *rule=&set->rules[i];
            if (!(remaining&rule->access) || vnode_vid(rule->anchor)!=rule->vid) continue;
            int match=0;
            if (rule->directory && directory) {
                if (vnode_issubdir(directory, rule->anchor, &match, ctx)) match=0;
            } else if (!rule->directory && object==rule->anchor) {
                match=1;
            }
            if (match) remaining&=~rule->access;
        }
        if (remaining) return EACCES;
    }
    return 0;
}

int
rd_landlock_lookup_exec(const char *path, vnode_t *result, vfs_context_t ctx)
{
    if (!rd_landlock_active()) return vnode_lookup(path,0,result,ctx);
    struct nameidata nd;
    NDINIT(&nd,LOOKUP,OP_LOOKUP,FOLLOW|WANTPARENT,UIO_SYSSPACE,CAST_USER_ADDR_T(path),ctx);
    int error=namei(&nd);
    if (error) return error;
    error=rd_landlock_check(nd.ni_vp,nd.ni_dvp,RD_LL_EXECUTE,ctx);
    nameidone(&nd);
    if (nd.ni_dvp) vnode_put(nd.ni_dvp);
    if (error) vnode_put(nd.ni_vp);
    else *result=nd.ni_vp;
    return error;
}

uint32_t
rd_landlock_create_right(enum vtype type)
{
    switch (type) {
    case VREG: return RD_LL_MAKE_REG;
    case VDIR: return RD_LL_MAKE_DIR;
    case VBLK: return RD_LL_MAKE_BLOCK;
    case VCHR: return RD_LL_MAKE_CHAR;
    case VLNK: return RD_LL_MAKE_SYM;
    case VSOCK: return RD_LL_MAKE_SOCK;
    case VFIFO: return RD_LL_MAKE_FIFO;
    default: return 0;
    }
}

uint32_t
rd_landlock_remove_right(enum vtype type)
{
    return type==VDIR ? RD_LL_REMOVE_DIR : RD_LL_REMOVE_FILE;
}

static int
rd_ll_close(struct fileglob *fg, vfs_context_t ctx __unused)
{
    rd_ll_ruleset_release(fg_get_data(fg));
    return 0;
}

static const struct fileops rd_ll_ops={
    .fo_type=DTYPE_RDXNU_LANDLOCK,.fo_read=rd_path_io,.fo_write=rd_path_io,
    .fo_ioctl=rd_path_ioctl,.fo_select=rd_path_select,.fo_close=rd_ll_close,
    .fo_kqfilter=rd_path_filter,.fo_drain=rd_path_drain,
};

static int
rd_ll_create(proc_t p, user_addr_t address, uint64_t size, uint64_t flags, int32_t *result)
{
    if (flags==1) {
        if (address || size) return EINVAL;
        *result=1;
        return 0;
    }
    if (flags || size<sizeof(uint64_t)) return EINVAL;
    if (size>PAGE_SIZE) return E2BIG;
    uint64_t handled;
    int error=copyin(address,&handled,sizeof(handled));
    if (error) return error;
    if (handled&~(uint64_t)RD_LL_ABI1_MASK) return EINVAL;
    if (!handled) return ENOMSG;
    for (uint64_t offset=sizeof(handled); offset<size;) {
        uint8_t tail[64];
        size_t count=MIN(size-offset,sizeof(tail));
        error=copyin(address+offset,tail,count);
        if (error) return error;
        for (size_t i=0; i<count; i++) if (tail[i]) return E2BIG;
        offset+=count;
    }

    struct rd_ll_ruleset *set=kalloc_type(struct rd_ll_ruleset,Z_WAITOK|Z_ZERO);
    if (!set) return ENOMEM;
    os_ref_init(&set->refs,NULL);
    lck_mtx_init(&set->lock,&rd_ll_group,LCK_ATTR_NULL);
    set->handled=(uint32_t)handled;

    struct fileproc *fp;
    int fd;
    error=falloc_withinit(p,current_cached_proc_cred(p),vfs_context_current(),&fp,&fd,NULL,NULL);
    if (error) {
        rd_ll_ruleset_release(set);
        return error;
    }
    fp->fp_glob->fg_ops=&rd_ll_ops;
    fp_set_data(fp,set);
    fp->fp_flags|=FP_CLOEXEC;
    proc_fdlock(p);
    procfdtbl_releasefd(p,fd,NULL);
    fp_drop(p,fd,fp,1);
    proc_fdunlock(p);
    *result=fd;
    return 0;
}

static int
rd_ll_add(proc_t p, struct rd_ll_ruleset *set, uint64_t rule_type, user_addr_t address)
{
    if (rule_type!=1) return EINVAL;
    struct { uint64_t access; int32_t fd; } __attribute__((packed)) rule;
    _Static_assert(sizeof(rule)==12,"Linux Landlock path-beneath attribute");
    int error=copyin(address,&rule,sizeof(rule));
    if (error) return error;
    if (rule.access&~(uint64_t)set->handled) return EINVAL;
    if (!rule.access) return ENOMSG;
    struct fileproc *fp;
    error=fp_get_ftype(p,rule.fd,DTYPE_VNODE,ENOTTY,&fp);
    if (error) return error;
    vnode_t vnode=(vnode_t)fp_get_data(fp);
    error=vnode_getwithref(vnode);
    if (!error) {
        bool directory=vnode_isdir(vnode);
        if (!directory && (rule.access&~(uint64_t)RD_LL_FILE_MASK)) error=EINVAL;
        else error=vnode_ref(vnode);
        if (!error) {
            lck_mtx_lock(&set->lock);
            if (set->count==RD_LL_MAX_RULES) error=E2BIG;
            else set->rules[set->count++]=(struct rd_ll_rule){
                .anchor=vnode,.vid=vnode_vid(vnode),
                .access=(uint32_t)rule.access,.directory=directory,
            };
            lck_mtx_unlock(&set->lock);
            if (error) vnode_rele(vnode);
        }
        vnode_put(vnode);
    }
    fp_drop(p,rule.fd,fp,0);
    return error;
}

bool rd_linux_cap_admin(proc_t);

static int
rd_ll_restrict(proc_t p, struct rd_ll_ruleset *set)
{
    if (!(os_atomic_load(&p->p_ladvflag,acquire)&P_RDXNU_NO_NEW_PRIVS) &&
        !rd_linux_cap_admin(p)) return EPERM;
    struct uthread *thread=current_uthread();
    struct rd_landlock_layer *previous=thread->rd_linux_landlock;
    if (previous && previous->depth==RD_LL_MAX_LAYERS) return E2BIG;
    struct rd_landlock_layer *layer=kalloc_type(struct rd_landlock_layer,Z_WAITOK|Z_ZERO);
    if (!layer) return ENOMEM;
    os_ref_init(&layer->refs,NULL);
    os_ref_retain(&set->refs);
    layer->set=set;
    layer->previous=previous;
    layer->depth=previous?previous->depth+1:1;
    lck_mtx_lock(&set->lock);
    layer->count=set->count;
    lck_mtx_unlock(&set->lock);
    thread->rd_linux_landlock=layer;
    return 0;
}

int
rd_landlock_call(proc_t p, unsigned nr, uint64_t first, uint64_t second,
    uint64_t third, uint64_t fourth, int32_t *result)
{
    if (nr==444) return rd_ll_create(p, first, second, third, result);
    if (nr==445 ? fourth!=0 : second!=0) return EINVAL;
    struct fileproc *fp;
    int error=fp_lookup(p,(int)first,&fp,0);
    if (error) return error;
    if (fp->fp_glob->fg_ops!=&rd_ll_ops) error=ENOTTY;
    else {
        struct rd_ll_ruleset *set=fp_get_data(fp);
        error=nr==445?rd_ll_add(p,set,second,third):rd_ll_restrict(p,set);
    }
    fp_drop(p,(int)first,fp,0);
    return error;
}
