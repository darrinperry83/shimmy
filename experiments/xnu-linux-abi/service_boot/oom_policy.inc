/* Included with the domain binding table. The exact Linux score and privileged
 * floor live with the process identity across exec. Native memorystatus owns
 * eviction ordering. Its highest guest band is relative protection. */
#include <sys/kern_memorystatus.h>

static LCK_MTX_DECLARE(rd_oom_lock, &rd_linux_domain_group);

static struct rd_linux_domain_binding *
rd_oom_binding_locked(proc_t p)
{
    uint64_t identity = proc_uniqueid(p);
    struct rd_linux_domain_binding *entry;
    LIST_FOREACH(entry, &rd_linux_domain_bindings[identity & 127], link) {
        if (entry->identity == identity && entry->alive) return entry;
    }
    return NULL;
}

int
rd_linux_oom_score(proc_t p)
{
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_oom_binding_locked(p);
    int score = entry ? entry->oom_score : 0;
    lck_spin_unlock(&rd_linux_domain_lock);
    return score;
}

#if CONFIG_MEMORYSTATUS
static int
rd_oom_band(int score)
{
    if (score < 0) {
        return JETSAM_PRIORITY_DEFAULT +
            (-score * (JETSAM_PRIORITY_CRITICAL - JETSAM_PRIORITY_DEFAULT) + 999) / 1000;
    }
    return JETSAM_PRIORITY_DEFAULT -
        (score * (JETSAM_PRIORITY_DEFAULT - JETSAM_PRIORITY_BACKGROUND) + 999) / 1000;
}

/* Called before pinsertchild places the unpublished child in its native bucket.
 * An exec shadow obtains the score from the original process's binding. */
void
rd_linux_oom_prepare_child(proc_t child)
{
    int score = rd_linux_oom_score(child);
    if (score && !(child->p_memstat_state & P_MEMSTAT_INTERNAL)) {
        child->p_memstat_requestedpriority = rd_oom_band(score);
        child->p_memstat_effectivepriority = child->p_memstat_requestedpriority;
    }
}
#endif

int
rd_linux_oom_set_current(proc_t p, int score, bool privileged)
{
#if CONFIG_MEMORYSTATUS
    int error = 0;
    if (p != current_proc() || score < -1000 || score > 1000) return EINVAL;
    if (!(os_atomic_load(&p->p_ladvflag, relaxed) & P_RDXNU_LINUX) ||
        (p->p_memstat_state & P_MEMSTAT_INTERNAL)) return EPERM;

    lck_mtx_lock(&rd_oom_lock);
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry = rd_oom_binding_locked(p);
    if (!entry) error = ESRCH;
    else if (!privileged && score < entry->oom_floor) error = EACCES;
    lck_spin_unlock(&rd_linux_domain_lock);

    if (!error) {
        error = memorystatus_set_priority(p, rd_oom_band(score),
            p->p_memstat_userdata, MEMSTAT_PRIORITY_NO_AGING);
    }
    if (!error) {
        lck_spin_lock(&rd_linux_domain_lock);
        entry = rd_oom_binding_locked(p);
        if (entry) {
            entry->oom_score = score;
            if (privileged) entry->oom_floor = score;
        }
        lck_spin_unlock(&rd_linux_domain_lock);
    }
    lck_mtx_unlock(&rd_oom_lock);
    return error;
#else
    (void)p; (void)score; (void)privileged;
    return ENOTSUP;
#endif
}
