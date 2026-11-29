/* Membership must outlive pstats, which XNU frees before publishing a zombie.
 * This index contains only stable native unique IDs and owned domain references;
 * native proc tables, child lists, wait status and reap ownership are authoritative.
 * Shadow exec procs share a logical ID and do not add/remove a binding. */
#include <sys/sysctl.h>
#include <pexpert/pexpert.h>
#include <sys/file_internal.h>
#include <sys/vnode_internal.h>
#include <sys/vnode_if.h>
#include <sys/ttycom.h>
#include <sys/termios.h>
#include <net/if.h>
#include <net/kpi_interface.h>
static uint64_t rd_linux_domains_live;
struct rd_linux_domain_binding {
    LIST_ENTRY(rd_linux_domain_binding) link;
    uint64_t identity;
    struct rd_linux_domain *domain;
    pid_t pid;
    uint64_t cgroup;
    bool alive;
    uint64_t tasks;
    struct rd_pidns *pid_ns, *pid_children;
    struct rd_utsns *uts;
    struct rd_mntns *mntns;
    struct rd_cg_cpu_time cpu_baseline,cpu_observed;
};
static LIST_HEAD(rd_linux_domain_bucket,rd_linux_domain_binding) rd_linux_domain_bindings[128];
static LCK_GRP_DECLARE(rd_linux_domain_group,"rd_linux_domain");
static LCK_SPIN_DECLARE(rd_linux_domain_lock,&rd_linux_domain_group);
static int rd_cg_pids_check_locked(struct rd_cg_tree *,uint64_t);
static void rd_cg_tasks_move_locked(struct rd_cg_tree *,uint64_t,uint64_t,uint64_t);
static LIST_HEAD(,rd_linux_domain) rd_linux_network_owners =
    LIST_HEAD_INITIALIZER(rd_linux_network_owners);

#include "rdxnu_linux_pidns.inc"

struct rd_mntns *
rd_linux_mntns_hold(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_mntns *ns=entry?entry->mntns:NULL;
    if(ns)os_ref_retain(&ns->refs);
    lck_spin_unlock(&rd_linux_domain_lock);
    return ns;
}

void
rd_linux_mntns_release(struct rd_mntns *ns)
{
    if(ns&&!os_ref_release(&ns->refs))ns->destroy(ns);
}

int
rd_linux_mntns_replace(proc_t p,struct rd_mntns *expected,struct rd_mntns *fresh)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    int error=!entry?EPERM:entry->mntns!=expected?EAGAIN:0;
    if(!error)entry->mntns=fresh;
    lck_spin_unlock(&rd_linux_domain_lock);
    if(!error)rd_linux_mntns_release(expected);
    return error;
}

struct rd_utsns {
    os_refcnt_t refs;
    uint64_t ino;
    char node[RD_LINUX_HOSTNAME_SIZE], domain[RD_LINUX_HOSTNAME_SIZE];
};
static uint64_t rd_uts_next;
static uint64_t rd_uts_live;
SYSCTL_QUAD(_kern,OID_AUTO,rdxnu_uts_namespaces_live,CTLFLAG_RD,
    &rd_uts_live,"Live Linux UTS namespaces");

static struct rd_utsns *
rd_uts_alloc(void)
{
    struct rd_utsns *ns=kalloc_type(struct rd_utsns,Z_WAITOK|Z_ZERO);
    if(ns){
        os_ref_init(&ns->refs,NULL);
        ns->ino=(1ULL<<62)|os_atomic_inc_orig(&rd_uts_next,relaxed);
        os_atomic_inc(&rd_uts_live,relaxed);
    }
    return ns;
}

void
rd_linux_uts_release(struct rd_utsns *ns)
{
    if(ns&&!os_ref_release(&ns->refs)){
        kfree_type(struct rd_utsns,ns);
        os_atomic_dec(&rd_uts_live,relaxed);
    }
}

uint64_t
rd_linux_uts_ino(struct rd_utsns *ns)
{
    return ns->ino;
}

struct rd_utsns *
rd_linux_uts_hold(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_utsns *ns=entry?entry->uts:NULL;
    if(ns)os_ref_retain(&ns->refs);
    lck_spin_unlock(&rd_linux_domain_lock);
    return ns;
}

static void
rd_uts_copy(struct rd_utsns *dest,const struct rd_utsns *source)
{
    memcpy(dest->node,source->node,sizeof(dest->node));
    memcpy(dest->domain,source->domain,sizeof(dest->domain));
}

int
rd_linux_uts_authorize(proc_t p)
{
    return rd_linux_domain_id(p)?suser(kauth_cred_get(),NULL):EPERM;
}

int
rd_linux_uts_unshare(proc_t p)
{
    int error=rd_linux_uts_authorize(p);
    if(error)return error;
    struct rd_utsns *fresh=rd_uts_alloc();
    if(!fresh)return ENOMEM;
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_utsns *old=entry?entry->uts:NULL;
    if(old){
        rd_uts_copy(fresh,old);
        entry->uts=fresh;
    }
    lck_spin_unlock(&rd_linux_domain_lock);
    rd_linux_uts_release(old?old:fresh);
    return old?0:EPERM;
}

int
rd_linux_uts_join(proc_t p,struct rd_utsns *ns)
{
    int error=rd_linux_uts_authorize(p);
    if(error)return error;
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_utsns *old=entry?entry->uts:NULL;
    if(entry){
        os_ref_retain(&ns->refs);
        entry->uts=ns;
    }
    lck_spin_unlock(&rd_linux_domain_lock);
    rd_linux_uts_release(old);
    return entry?0:EPERM;
}

static int rd_linux_domain_bind(struct proc *p,struct rd_linux_domain *domain,struct proc *parent,bool new_uts)
{
    struct rd_linux_domain_binding *fresh=kalloc_type(struct rd_linux_domain_binding,Z_WAITOK|Z_ZERO|Z_NOFAIL);
    struct rd_utsns *private=new_uts?rd_uts_alloc():NULL;
    if(new_uts&&!private){kfree_type(struct rd_linux_domain_binding,fresh);return ENOMEM;}
    fresh->identity=proc_uniqueid(p);fresh->domain=domain;
    fresh->pid=proc_getpid(p);fresh->alive=true;fresh->tasks=1;
    struct rd_linux_domain_bucket *bucket=&rd_linux_domain_bindings[fresh->identity&127];
    struct rd_cg_tree *tree=rd_cg_membership_lock(domain);
    bool changed=false;
    int error=rd_domain_binding_locked(fresh->identity)?EBUSY:0;
    struct rd_linux_domain_binding *source=parent?rd_domain_binding_locked(proc_uniqueid(parent)):NULL;
    if(!error&&source&&source->domain==domain){
        fresh->cgroup=source->cgroup;
        error=rd_cg_pids_check_locked(tree,fresh->cgroup);
        if(!error)error=rd_pidns_inherit_locked(source,fresh);
        if(!error&&source->mntns){
            fresh->mntns=source->mntns;
            os_ref_retain(&fresh->mntns->refs);
        }
    }
    if(!error){
        struct rd_utsns *shared=source&&source->domain==domain?source->uts:domain->uts;
        if(private)rd_uts_copy(private,shared);
        else os_ref_retain(&shared->refs);
        fresh->uts=private?private:shared;
        LIST_INSERT_HEAD(bucket,fresh,link);
        changed=rd_cg_membership_change_locked(tree,UINT64_MAX,fresh->cgroup);
        rd_cg_tasks_move_locked(tree,UINT64_MAX,fresh->cgroup,fresh->tasks);
        if(tree)tree->groups[fresh->cgroup].references++;
    }
    rd_cg_membership_unlock(tree);rd_cg_membership_notify(domain,changed);
    if(error){rd_linux_uts_release(private);kfree_type(struct rd_linux_domain_binding,fresh);return error;}
    return 0; /* Binding takes the caller's owned domain reference. */
}

struct rd_linux_domain *rd_linux_domain_hold(struct proc *p)
{
    uint64_t identity=proc_uniqueid(p);
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry;
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)if(entry->identity==identity)break;
    struct rd_linux_domain *d=entry?entry->domain:NULL;
    if(d)os_ref_retain(&d->references);
    lck_spin_unlock(&rd_linux_domain_lock);
    return d;
}
int rd_linux_domain_inherit(struct proc *parent,struct proc *child,bool new_uts)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(parent);
    if(!domain)return 0;
    int error=rd_linux_domain_bind(child,domain,parent,new_uts);
    if(error)rd_linux_domain_release(domain);
    return error;
}
void rd_linux_domain_forget(struct proc *p)
{
    if(!p->p_proc_ro||proc_is_shadow(p))return;
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);if(!domain)return;
    uint64_t identity=proc_uniqueid(p);bool changed=false;
    struct rd_cg_tree *tree=rd_cg_membership_lock(domain);struct rd_linux_domain_binding *entry;
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)if(entry->identity==identity)break;
    if(entry){
        if(entry->alive)changed=rd_cg_membership_change_locked(tree,entry->cgroup,UINT64_MAX);
        rd_cg_tasks_move_locked(tree,entry->cgroup,UINT64_MAX,entry->tasks);
        if(tree)rd_cg_drop_locked(tree,(unsigned)entry->cgroup);
        /* An allocation failure after forkproc must leave the namespace
         * available for the first successfully published child. */
        struct rd_pidns *ns=entry->pid_ns;
        if(ns&&!ns->published&&ns->init_identity==entry->identity){
            ns->init_identity=0;ns->init_pid=0;
        }
        LIST_REMOVE(entry,link);
    }
    rd_cg_membership_unlock(tree);rd_cg_membership_notify(domain,changed);
    if(entry){
        rd_pidns_release(entry->pid_children);
        rd_pidns_release(entry->pid_ns);
        rd_linux_uts_release(entry->uts);
        rd_linux_mntns_release(entry->mntns);
        rd_linux_domain_release(entry->domain);
        kfree_type(struct rd_linux_domain_binding,entry);
    }
    rd_linux_domain_release(domain);
}
void rd_linux_domain_release(struct rd_linux_domain *d)
{
    if(d&&os_ref_release(&d->references)==0){
        os_atomic_dec(&rd_linux_domains_live,relaxed);
        rd_linux_uts_release(d->uts);
        rd_cg_tree_destroy(d->cgroup);
        if (d->network_interface) {
            lck_spin_lock(&rd_linux_domain_lock);
            LIST_REMOVE(d,network_owner);
            lck_spin_unlock(&rd_linux_domain_lock);
            ifnet_release(d->network_interface);
        }
        if(d->console_file)(void)fg_drop(FG_NOPROC,d->console_file);
        if(d->command_line)kfree_data(d->command_line,d->command_line_length+1);
        kfree_type(struct rd_linux_domain,d);
    }
}
uint64_t rd_linux_domain_id(struct proc *p)
{
    struct rd_linux_domain *d=rd_linux_domain_hold(p);
    uint64_t identity=d?d->identity:0;rd_linux_domain_release(d);return identity;
}

void rd_linux_uts_names(proc_t p,struct rd_linux_domain *fallback,char *node,char *domain)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=p?rd_domain_binding_locked(proc_uniqueid(p)):NULL;
    struct rd_utsns *ns=entry?entry->uts:fallback?fallback->uts:NULL;
    if(ns){
        if(node)memcpy(node,ns->node,RD_LINUX_HOSTNAME_SIZE);
        if(domain)memcpy(domain,ns->domain,RD_LINUX_HOSTNAME_SIZE);
    }
    lck_spin_unlock(&rd_linux_domain_lock);
    if(!ns&&node){
        extern char hostname[];
        extern lck_mtx_t hostname_lock;
        lck_mtx_lock(&hostname_lock);
        strlcpy(node, hostname, RD_LINUX_HOSTNAME_SIZE);
        lck_mtx_unlock(&hostname_lock);
    }
    if(!ns&&domain)strlcpy(domain,"(none)",RD_LINUX_HOSTNAME_SIZE);
}

int rd_linux_uts_set_name(proc_t p,bool domain,const char name[RD_LINUX_HOSTNAME_SIZE])
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    if(entry)memcpy(domain?entry->uts->domain:entry->uts->node,name,RD_LINUX_HOSTNAME_SIZE);
    lck_spin_unlock(&rd_linux_domain_lock);
    return entry?0:EPERM;
}
/* Command 1 preserves the original controlling-terminal capture policy.
 * Command 2 explicitly selects an already-open read/write terminal on fd 0;
 * init need not acquire it as its controlling terminal before handing it to
 * getty. Holding the real fileglob prevents PTY minor reuse across stdio edits.
 * This root-only bootstrap interface never opens a user-supplied host path. */
static int rd_linux_domain_capture_console(proc_t p,struct rd_linux_domain *domain,bool explicit)
{
    struct fileproc *fp=NULL;vnode_t vp=NULLVP;
    int error=fp_getfvp(p,0,&fp,&vp);if(error)return explicit?error:0;
    dev_t terminal_device=NODEV;
    bool terminal=vnode_vtype(vp)==VCHR&&!proc_gettty_dev(p,&terminal_device)&&terminal_device==vnode_specrdev(vp);
    if(explicit){
        terminal=false;error=ENOTTY;
        if(vnode_vtype(vp)==VCHR&&(fp->fp_glob->fg_flag&(FREAD|FWRITE))==(FREAD|FWRITE)){
            error=vnode_getwithref(vp);
            if(!error){struct termios attributes={};
                error=VNOP_IOCTL(vp,TIOCGETA,(caddr_t)&attributes,FREAD|FWRITE,vfs_context_current());
                terminal=!error;vnode_put(vp);}
        }
    }
    if(terminal){proc_fdlock(p);fg_ref(p,fp->fp_glob);domain->console_file=fp->fp_glob;proc_fdunlock(p);}
    fp_drop(p,0,fp,0);return explicit?error:0;
}
struct rd_linux_domain *rd_linux_domain_console(proc_t p,dev_t *device)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);if(!domain)return NULL;
    if(domain->console_file){*device=vnode_specrdev((vnode_t)fg_get_data(domain->console_file));return domain;}
    rd_linux_domain_release(domain);return NULL;
}

bool rd_linux_domain_same(struct proc *a,struct proc *b)
{
    struct rd_linux_domain *first=rd_linux_domain_hold(a),*second=rd_linux_domain_hold(b);
    bool same=first==second;
    rd_linux_domain_release(first);rd_linux_domain_release(second);return same;
}
bool rd_linux_domain_target(struct proc *caller,struct proc *target)
{
    /* Retain the qualified, non-domain regression behavior. Domain callers
     * must resolve every target to a held native proc and match membership. */
    return !rd_linux_domain_id(caller)||rd_linux_domain_same(caller,target);
}
bool rd_linux_domain_leader(struct proc *p)
{
    struct rd_linux_domain *d=rd_linux_domain_hold(p);
    bool leader=d&&d->identity==proc_uniqueid(p)&&d->leader_pid==proc_getpid(p);
    rd_linux_domain_release(d);return leader;
}
bool rd_linux_domain_closing(struct proc *p)
{
    struct rd_linux_domain *d=rd_linux_domain_hold(p);
    bool closing=d&&os_atomic_load(&d->closing,acquire);
    rd_linux_domain_release(d);
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    closing=closing||(entry&&rd_pidns_closing_locked(entry->pid_ns));
    lck_spin_unlock(&rd_linux_domain_lock);
    return closing;
}
static int rd_linux_domain_kill_member(proc_t p,void *context)
{
    struct rd_linux_domain *d=context,*member=rd_linux_domain_hold(p);
    if(member==d&&proc_uniqueid(p)!=d->identity&&!proc_is_shadow(p))psignal(p,SIGKILL);
    rd_linux_domain_release(member);return PROC_RETURNED;
}
static int rd_linux_domain_filter(proc_t p,void *context)
{
    struct rd_linux_domain *d=context;
    if(proc_uniqueid(p)==d->identity||proc_is_shadow(p))return 0;
    struct rd_linux_domain *member=rd_linux_domain_hold(p);
    bool matches=member==d;rd_linux_domain_release(member);return matches;
}
void rd_linux_domain_exit(struct proc *p)
{
    if(proc_is_shadow(p))return;
    rd_cg_mark_exit(p);
    rd_pidns_exit(p);
    if(!rd_linux_domain_leader(p))return;
    struct rd_linux_domain *d=rd_linux_domain_hold(p);
    if(!d)return;
    os_atomic_store(&d->closing,1,release);
    /* Native iteration grants temporary proc references. Do not hold the proc
     * list or metadata lock while signalling, waiting for exec, or freeing. */
    proc_iterate(PROC_ALLPROCLIST,rd_linux_domain_kill_member,d,rd_linux_domain_filter,d);
    rd_linux_domain_release(d);
}

static int rd_linux_domain_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1,arg2,oidp)
    struct proc *p=req->p;
    if(!p||p!=current_proc())return EINVAL;
    if(req->newptr){
        uint32_t command=0;
        if(req->newlen!=sizeof(command))return EINVAL;
        int error=SYSCTL_IN(req,&command,sizeof(command));if(error)return error;
        if(command!=1&&command!=2)return EINVAL;
        if(kauth_cred_getuid(kauth_cred_get())!=0)return EPERM;
        if(!PE_parse_boot_argn("rdxnu_linux_elf",&error,sizeof(error))||!error)return ENOTSUP;
        proc_lock(p);
        struct uthread *first=TAILQ_FIRST(&p->p_uthlist);
        bool single=first&&TAILQ_NEXT(first,uu_list)==NULL;
        proc_unlock(p);
        if(!single)return ENOTSUP;
        if(rd_linux_domain_id(p))return EBUSY;
        struct rd_linux_domain *d=kalloc_type(struct rd_linux_domain,Z_WAITOK|Z_ZERO|Z_NOFAIL);
        os_ref_init(&d->references,NULL);d->identity=proc_uniqueid(p);d->leader_pid=proc_getpid(p);
        d->uts=rd_uts_alloc();
        if(!d->uts){(void)os_ref_release(&d->references);kfree_type(struct rd_linux_domain,d);return ENOMEM;}
        rd_linux_uts_names(NULL,NULL,d->uts->node,d->uts->domain);
        error=rd_linux_domain_capture_console(p,d,command==2);
        if(error){rd_linux_uts_release(d->uts);(void)os_ref_release(&d->references);kfree_type(struct rd_linux_domain,d);return error;}
        os_atomic_inc(&rd_linux_domains_live,relaxed);
        error=rd_linux_domain_bind(p,d,NULL,false);
        if(error){rd_linux_domain_release(d);return error;}
    }
    uint64_t identity=rd_linux_domain_id(p);
    return SYSCTL_OUT(req,&identity,sizeof(identity));
}
SYSCTL_PROC(_kern,OID_AUTO,rdxnu_linux_domain,CTLTYPE_QUAD|CTLFLAG_RW|CTLFLAG_LOCKED,
    0,0,rd_linux_domain_sysctl,"Q","Diagnostic current-process Linux domain admission; native IDs");
static int rd_linux_domains_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1,arg2,oidp)
    uint64_t live=os_atomic_load(&rd_linux_domains_live,relaxed);
    return SYSCTL_OUT(req,&live,sizeof(live));
}
SYSCTL_PROC(_kern,OID_AUTO,rdxnu_linux_domains_live,CTLTYPE_QUAD|CTLFLAG_RD|CTLFLAG_LOCKED,
    0,0,rd_linux_domains_sysctl,"Q","Live owned Linux domain objects");

/* The caller's domain reference pins the assignment and its ifnet reference.
 * XNU can recycle an ifnet, so control also requires the captured generation. */
struct ifnet *
rd_linux_domain_network_interface(struct rd_linux_domain *domain, uint64_t *generation)
{
    if (!domain) return NULL;
    lck_spin_lock(&rd_linux_domain_lock);
    struct ifnet *interface=domain->network_interface;
    if (generation) *generation=domain->network_generation;
    lck_spin_unlock(&rd_linux_domain_lock);
    return interface;
}

uint64_t
rd_linux_domain_network_id(proc_t p)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    uint64_t identity=rd_linux_domain_network_interface(domain,NULL)?domain->identity:0;
    rd_linux_domain_release(domain);
    return identity;
}

int rd_linux_if_generation(struct ifnet *,const char *,uint64_t *);

static int
rd_linux_network_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1,arg2,oidp)
    proc_t p=req->p;
    if (!p || p!=current_proc() || !req->newptr) return EINVAL;
    if (kauth_cred_getuid(kauth_cred_get()) ||
        (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX) ||
        !rd_linux_domain_leader(p)) return EPERM;
    proc_lock(p);
    struct uthread *first=TAILQ_FIRST(&p->p_uthlist);
    bool single=first && TAILQ_NEXT(first,uu_list)==NULL;
    proc_unlock(p);
    if (!single) return ENOTSUP;

    char name[IFNAMSIZ]={};
    size_t length=req->newlen;
    if (!length || length>sizeof(name)) return EINVAL;
    int error=SYSCTL_IN(req,name,length);
    if (error) return error;
    if (!name[length-1]) length--;
    if (!length || length>=sizeof(name) || strnlen(name,length)!=length) return EINVAL;

    struct ifnet *interface;
    error=ifnet_find_by_name(name,&interface);
    if (error) return error==ENXIO?ENODEV:error;
    uint64_t generation;
    error=rd_linux_if_generation(interface,name,&generation);
    if (error) {
        ifnet_release(interface);
        return error;
    }
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    lck_spin_lock(&rd_linux_domain_lock);
    if (!domain || domain->closing || domain->network_interface) {
        error=EBUSY;
    } else {
        struct rd_linux_domain *owner;
        LIST_FOREACH(owner,&rd_linux_network_owners,network_owner) {
            if (owner->network_interface==interface && owner->network_generation==generation) {
                error=EBUSY;
                break;
            }
        }
        if (!error) {
            domain->network_interface=interface;
            domain->network_generation=generation;
            LIST_INSERT_HEAD(&rd_linux_network_owners,domain,network_owner);
        }
    }
    lck_spin_unlock(&rd_linux_domain_lock);
    if (error) ifnet_release(interface);
    rd_linux_domain_release(domain);
    return error;
}
SYSCTL_PROC(_kern,OID_AUTO,rdxnu_linux_network_interface,CTLTYPE_STRING|CTLFLAG_WR|CTLFLAG_LOCKED,
    0,0,rd_linux_network_sysctl,"A","Assign a native interface to the calling bootstrap domain");

/* The Linux command line belongs to the boot domain, never Darwin bootargs.
 * Only its native root bootstrap leader can supply it, before Linux exec. */
int rd_linux_domain_cmdline(struct rd_linux_domain *d,char *text,size_t capacity,size_t *length)
{
    lck_spin_lock(&rd_linux_domain_lock);
    size_t used=d?d->command_line_length:0;
    if(capacity<used+2){lck_spin_unlock(&rd_linux_domain_lock);return EOVERFLOW;}
    if(used)memcpy(text,d->command_line,used);
    text[used]='\n';text[used+1]=0;*length=used+1;
    lck_spin_unlock(&rd_linux_domain_lock);return 0;
}
static int rd_linux_cmdline_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1,arg2,oidp)
    proc_t p=req->p;
    if(!p||p!=current_proc()||!req->newptr)return EINVAL;
    if(kauth_cred_getuid(kauth_cred_get())!=0||
        (os_atomic_load(&p->p_ladvflag,relaxed)&P_RDXNU_LINUX)||!rd_linux_domain_leader(p))return EPERM;
    /* Native sysctl drops newptr for zero-byte writes. Accept the usual
     * optional final string NUL so a one-byte NUL can explicitly clear it. */
    if(req->newlen>4095)return E2BIG;
    size_t supplied=req->newlen,length=supplied;
    char *input=kalloc_data(supplied+1,Z_WAITOK|Z_ZERO);if(!input)return ENOMEM;
    int error=SYSCTL_IN(req,input,supplied);
    if(!error&&length&&input[length-1]==0)length--;
    if(!error&&length>4094)error=E2BIG;
    for(size_t i=0;!error&&i<length;i++)if((unsigned char)input[i]<32||input[i]==127)error=EINVAL;
    if(error){kfree_data(input,supplied+1);return error;}
    char *text=kalloc_data(length+1,Z_WAITOK|Z_ZERO);
    if(text&&length)memcpy(text,input,length);
    kfree_data(input,supplied+1);if(!text)return ENOMEM;
    struct rd_linux_domain *d=rd_linux_domain_hold(p);
    if(!d){kfree_data(text,length+1);return ESRCH;}
    lck_spin_lock(&rd_linux_domain_lock);
    char *old=d->command_line;size_t old_length=d->command_line_length;
    d->command_line=text;d->command_line_length=length;
    lck_spin_unlock(&rd_linux_domain_lock);
    if(old)kfree_data(old,old_length+1);
    rd_linux_domain_release(d);return 0;
}
SYSCTL_PROC(_kern,OID_AUTO,rdxnu_linux_cmdline,CTLTYPE_STRING|CTLFLAG_WR|CTLFLAG_LOCKED,
    0,0,rd_linux_cmdline_sysctl,"A","Current domain Linux boot command line; native bootstrap only");
