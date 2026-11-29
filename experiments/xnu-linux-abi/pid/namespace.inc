/* The domain owns mounts, cgroups and the native process boundary. PID
 * namespaces project identities within that boundary. Their metadata is
 * separate from task and proc layouts and survives an exec shadow handoff. */
enum { RD_PIDNS_MAX_DEPTH = 32 };
static uint64_t rd_pidns_live;
SYSCTL_QUAD(_kern, OID_AUTO, rdxnu_pid_namespaces_live, CTLFLAG_RD,
    &rd_pidns_live, "Live nested Linux PID namespaces");
struct rd_pidns {
    os_refcnt_t refs;
    struct rd_pidns *parent;
    unsigned depth;
    pid_t init_pid;
    uint64_t init_identity;
    bool published;
    bool closing;
};

static struct rd_linux_domain_binding *
rd_domain_binding_locked(uint64_t identity)
{
    struct rd_linux_domain_binding *member;
    LIST_FOREACH(member, &rd_linux_domain_bindings[identity & 127], link)
        if (member->identity == identity)
            return member;
    return NULL;
}

static void
rd_pidns_retain(struct rd_pidns *ns)
{
    if (ns)
        os_ref_retain(&ns->refs);
}

void
rd_pidns_release(struct rd_pidns *ns)
{
    while (ns && !os_ref_release(&ns->refs)) {
        struct rd_pidns *parent = ns->parent;
        kfree_type(struct rd_pidns, ns);
        os_atomic_dec(&rd_pidns_live, relaxed);
        ns = parent;
    }
}

static bool
rd_pidns_contains(struct rd_pidns *view, struct rd_pidns *member)
{
    while (member && member != view)
        member = member->parent;
    return member == view;
}

static bool
rd_pidns_closing_locked(struct rd_pidns *ns)
{
    for (; ns; ns = ns->parent)
        if (ns->closing)
            return true;
    return false;
}

static int
rd_pidns_inherit_locked(struct rd_linux_domain_binding *parent,
    struct rd_linux_domain_binding *child)
{
    struct rd_pidns *ns = parent->pid_children ?: parent->pid_ns;
    if (!ns)
        return 0;
    if (rd_pidns_closing_locked(ns))
        return ENOMEM;
    if (ns->init_identity && !ns->published)
        return EAGAIN;
    if (!ns->init_identity) {
        ns->init_pid = child->pid;
        ns->init_identity = child->identity;
    }
    rd_pidns_retain(ns);
    child->pid_ns = ns;
    return 0;
}

int
rd_pidns_fork_error(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_pidns *ns = entry ? entry->pid_children ?: entry->pid_ns : NULL;
    int error = rd_pidns_closing_locked(ns) ? ENOMEM : 0;
    lck_spin_unlock(&rd_linux_domain_lock);
    return error;
}

void
rd_pidns_publish(proc_t child)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(child));
    struct rd_pidns *ns = entry ? entry->pid_ns : NULL;
    if (ns && ns->init_identity == entry->identity)
        ns->published = true;
    lck_spin_unlock(&rd_linux_domain_lock);
}

int
rd_linux_unshare(proc_t p, uint64_t flags)
{
    const uint64_t newpid = 0x20000000;
    if (!flags)
        return 0;
    if (flags == RD_CLONE_NEWUTS)
        return rd_linux_uts_unshare(p);
    if (flags != newpid)
        return ENOTSUP;
    if (suser(kauth_cred_get(), NULL))
        return EPERM;

    proc_lock(p);
    struct uthread *thread = TAILQ_FIRST(&p->p_uthlist);
    bool multithreaded = thread && TAILQ_NEXT(thread, uu_list);
    proc_unlock(p);
    if (multithreaded)
        return EINVAL;

    struct rd_pidns *ns = kalloc_type(struct rd_pidns, Z_WAITOK | Z_ZERO);
    if (!ns)
        return ENOMEM;
    os_ref_init(&ns->refs, NULL);
    os_atomic_inc(&rd_pidns_live, relaxed);

    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(p));
    int error = 0;
    if (!entry)
        error = EPERM;
    else if (entry->pid_children || (entry->pid_ns && entry->pid_ns->depth >= RD_PIDNS_MAX_DEPTH))
        error = EINVAL;
    else if (rd_pidns_closing_locked(entry->pid_ns))
        error = ENOMEM;
    else {
        ns->parent = entry->pid_ns;
        rd_pidns_retain(ns->parent);
        ns->depth = ns->parent ? ns->parent->depth + 1 : 1;
        entry->pid_children = ns;
    }
    lck_spin_unlock(&rd_linux_domain_lock);
    if (error)
        rd_pidns_release(ns);
    return error;
}

struct rd_pidns *
rd_pidns_hold(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_pidns *ns = entry ? entry->pid_ns : NULL;
    rd_pidns_retain(ns);
    lck_spin_unlock(&rd_linux_domain_lock);
    return ns;
}

bool
rd_pidns_same(proc_t first, proc_t second)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *a = rd_domain_binding_locked(proc_uniqueid(first));
    struct rd_linux_domain_binding *b = rd_domain_binding_locked(proc_uniqueid(second));
    bool same = (a ? a->pid_ns : NULL) == (b ? b->pid_ns : NULL);
    lck_spin_unlock(&rd_linux_domain_lock);
    return same;
}

static pid_t
rd_pidns_project_locked(struct rd_linux_domain *domain, struct rd_pidns *view,
    struct rd_linux_domain_binding *target)
{
    if (!target || target->domain != domain || !rd_pidns_contains(view, target->pid_ns))
        return 0;
    uint64_t init_identity = view ? view->init_identity : domain->identity;
    return init_identity == target->identity ? 1 : target->pid;
}

/* Signals and waits can refer to a zombie by native PID. Its binding remains
 * valid until native reap. Never acquire the proc-list lock to translate it. */
static pid_t
rd_pidns_number_locked(struct rd_linux_domain *domain, struct rd_pidns *view, pid_t native)
{
    if (native <= 0)
        return native;
    if (!view)
        return native == domain->leader_pid ? 1 : native;
    for (unsigned i = 0; i < sizeof(rd_linux_domain_bindings) / sizeof(rd_linux_domain_bindings[0]); i++) {
        struct rd_linux_domain_binding *target;
        LIST_FOREACH(target, &rd_linux_domain_bindings[i], link)
            if (target->pid == native)
                return rd_pidns_project_locked(domain, view, target);
    }
    return 0;
}

pid_t
rd_pidns_number(struct rd_linux_domain *domain, struct rd_pidns *view, pid_t native)
{
    lck_spin_lock(&rd_linux_domain_lock);
    pid_t visible = rd_pidns_number_locked(domain, view, native);
    lck_spin_unlock(&rd_linux_domain_lock);
    return visible;
}

pid_t
rd_pidns_project(struct rd_linux_domain *domain, struct rd_pidns *view, proc_t target)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(target));
    pid_t pid = rd_pidns_project_locked(domain, view, entry);
    lck_spin_unlock(&rd_linux_domain_lock);
    return pid;
}

pid_t
rd_pidns_parent_in_view(struct rd_linux_domain *domain, struct rd_pidns *view, proc_t target)
{
    proc_t parent = proc_parent(target);
    if (!parent)
        return 0;
    pid_t pid = rd_pidns_project(domain, view, parent);
    proc_rele(parent);
    return pid;
}

static pid_t
rd_pidns_native_pid_locked(struct rd_linux_domain *domain, struct rd_pidns *view, pid_t visible)
{
    pid_t init_pid = view ? view->init_pid : domain->leader_pid;
    return visible == 1 ? init_pid : visible == init_pid ? 0 : visible;
}

proc_t
rd_pidns_resolve(struct rd_linux_domain *domain, struct rd_pidns *view, pid_t visible)
{
    if (visible <= 0)
        return PROC_NULL;
    lck_spin_lock(&rd_linux_domain_lock);
    pid_t native = rd_pidns_native_pid_locked(domain, view, visible);
    lck_spin_unlock(&rd_linux_domain_lock);
    proc_t target = native ? proc_find(native) : PROC_NULL;
    if (target && rd_pidns_project(domain, view, target) != visible) {
        proc_rele(target);
        return PROC_NULL;
    }
    return target;
}

bool
rd_pidns_init(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(p));
    bool init = entry && (entry->pid_ns ? entry->pid_ns->init_identity == entry->identity :
        entry->domain->identity == entry->identity);
    lck_spin_unlock(&rd_linux_domain_lock);
    return init;
}

/* Only called under the native process-list lock by orphan adoption. */
pid_t
rd_pidns_init_native(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_domain_binding_locked(proc_uniqueid(p));
    struct rd_pidns *ns = entry ? entry->pid_ns : NULL;
    pid_t init = ns && !ns->closing ? ns->init_pid : 0;
    lck_spin_unlock(&rd_linux_domain_lock);
    return init;
}

static int
rd_pidns_kill_member(proc_t p, void *context)
{
    struct rd_pidns *ns = context;
    if (proc_is_shadow(p) || proc_uniqueid(p) == ns->init_identity)
        return PROC_RETURNED;
    struct rd_pidns *member = rd_pidns_hold(p);
    if (rd_pidns_contains(ns, member))
        psignal(p, SIGKILL);
    rd_pidns_release(member);
    return PROC_RETURNED;
}

static void
rd_pidns_exit(proc_t p)
{
    struct rd_pidns *ns = rd_pidns_hold(p);
    if (ns && ns->init_identity == proc_uniqueid(p)) {
        lck_spin_lock(&rd_linux_domain_lock);
        ns->closing = true;
        lck_spin_unlock(&rd_linux_domain_lock);
        proc_iterate(PROC_ALLPROCLIST, rd_pidns_kill_member, ns, NULL, NULL);
    }
    rd_pidns_release(ns);
}
