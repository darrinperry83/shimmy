/* Included after the native domain index. Group history is in native clock
 * ticks so charging a migration or exit does not round away CPU time. */
#include <kern/recount.h>
#include <kern/smr.h>
#include <mach/mach_time.h>

static struct rd_cg_cpu_time
rd_cg_cpu_sample(proc_t p)
{
    task_t task = proc_task(p);
    if (!task) {
        return (struct rd_cg_cpu_time){};
    }
    struct recount_times_mach times = recount_task_times(task);
    return (struct rd_cg_cpu_time){times.rtm_user, times.rtm_system};
}

static struct rd_cg_cpu_time
rd_cg_cpu_delta(struct rd_linux_domain_binding *entry, struct rd_cg_cpu_time now)
{
    entry->cpu_observed.user = MAX(now.user, entry->cpu_observed.user);
    entry->cpu_observed.system = MAX(now.system, entry->cpu_observed.system);
    return (struct rd_cg_cpu_time){
        entry->cpu_observed.user - entry->cpu_baseline.user,
        entry->cpu_observed.system - entry->cpu_baseline.system,
    };
}

/* Attribute the elapsed time to the old group and its ancestors exactly once,
 * then start a new interval for the same task in its next group. */
static void
rd_cg_cpu_charge(struct rd_cg_tree *tree, struct rd_linux_domain_binding *entry,
    struct rd_cg_cpu_time now)
{
    struct rd_cg_cpu_time delta = rd_cg_cpu_delta(entry, now);
    entry->cpu_baseline = entry->cpu_observed;
    unsigned slot = (unsigned)entry->cgroup;
    for (unsigned depth = 0; depth < RD_CG_CAPACITY; depth++) {
        assert(slot < RD_CG_CAPACITY && tree->groups[slot].used);
        struct rd_cg_group *group = &tree->groups[slot];
        group->cpu_history.user += delta.user;
        group->cpu_history.system += delta.system;
        if (!slot) {
            return;
        }
        slot = (unsigned)group->parent;
    }
}

static int
rd_cg_cpu_members(struct rd_linux_domain *domain, struct rd_cg_group *group,
    struct rd_cg_cpu_time *total)
{
    struct rd_cg_tree *tree = domain->cgroup;
    unsigned ancestor = (unsigned)(group - tree->groups);
    if (group->population > SIZE_MAX / sizeof(struct rd_linux_domain_binding *)) {
        return EOVERFLOW;
    }
    size_t capacity = (size_t)group->population;
    *total = group->cpu_history;
    if (!capacity) {
        return 0;
    }

    bool included[RD_CG_CAPACITY] = {};
    for (unsigned slot = 0; slot < RD_CG_CAPACITY; slot++) {
        if (tree->groups[slot].used) {
            included[slot] = rd_cg_below(tree, slot, ancestor);
        }
    }
    struct rd_linux_domain_binding **members =
        kalloc_type(struct rd_linux_domain_binding *, capacity, Z_WAITOK);
    if (!members) {
        return ENOMEM;
    }
    /* The tree mutex pins the collected bindings through membership removal.
     * Keep the native domain spin lock out of scheduler accounting. */
    size_t count = 0;
    lck_spin_lock(&rd_linux_domain_lock);
    for (unsigned bucket = 0; bucket < 128; bucket++) {
        struct rd_linux_domain_binding *entry;
        LIST_FOREACH(entry, &rd_linux_domain_bindings[bucket], link) {
            if (entry->domain == domain && entry->alive &&
                entry->cgroup < RD_CG_CAPACITY && included[entry->cgroup]) {
                assert(count < capacity);
                members[count++] = entry;
            }
        }
    }
    lck_spin_unlock(&rd_linux_domain_lock);

    for (size_t i = 0; i < count; i++) {
        struct rd_linux_domain_binding *entry = members[i];
        struct rd_cg_cpu_time now = {};
        /* Do not wait for a shadow exec while holding the cgroup mutex. The
         * next sample uses the accounting XNU rolls into the exec task. */
        smr_proc_task_enter();
        proc_t p = proc_find_noref_smr(entry->pid);
        if (p && !proc_is_shadow(p) && proc_uniqueid(p) == entry->identity) {
            now = rd_cg_cpu_sample(p);
        }
        smr_proc_task_leave();
        struct rd_cg_cpu_time delta = rd_cg_cpu_delta(entry, now);
        total->user += delta.user;
        total->system += delta.system;
    }
    kfree_type(struct rd_linux_domain_binding *, capacity, members);
    return 0;
}

int
rd_cg_cpu_stat(struct rd_linux_domain *domain, struct rd_cg_group *group, char *text, size_t capacity)
{
    struct rd_cg_cpu_time total;
    int error = rd_cg_cpu_members(domain, group, &total);
    if (error) {
        return error;
    }
    uint64_t usage, user, system;
    absolutetime_to_nanoseconds(total.user + total.system, &usage);
    absolutetime_to_nanoseconds(total.user, &user);
    absolutetime_to_nanoseconds(total.system, &system);
    int length = snprintf(text, capacity, "usage_usec %llu\nuser_usec %llu\nsystem_usec %llu\n",
        usage / 1000, user / 1000, system / 1000);
    return length < 0 || (size_t)length >= capacity ? EOVERFLOW : 0;
}
