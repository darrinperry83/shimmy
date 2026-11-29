/* Hierarchy metadata over native domain members, never a second task table. */
#ifndef RDXNU_CGROUP_STATE_H
#define RDXNU_CGROUP_STATE_H
#define RD_CG_CAPACITY 1024
enum rd_cg_kind {RD_CG_DIR,RD_CG_PROCS,RD_CG_THREADS,RD_CG_CONTROLLERS,RD_CG_SUBTREE,
    RD_CG_EVENTS,RD_CG_TYPE,RD_CG_STAT,RD_CG_CPU_STAT,RD_CG_PIDS_MAX,RD_CG_PIDS_CURRENT,
    RD_CG_PIDS_PEAK,RD_CG_PIDS_EVENTS,RD_CG_PIDS_EVENTS_LOCAL,RD_CG_KIND_COUNT};
struct rd_cg_attrs {
    uid_t uid;
    gid_t gid;
    mode_t mode;
    bool mode_set;
};
struct rd_cg_cpu_time {
    uint64_t user;
    uint64_t system;
};
struct rd_cg_group {
    uint64_t id,parent,population,event_generation;
    bool used,removed;
    unsigned references;
    struct rd_cg_cpu_time cpu_history;
    uint64_t pids_limit,pids_current,pids_peak,pids_events,pids_events_local;
    bool pids_subtree;
    struct rd_cg_attrs attrs[RD_CG_KIND_COUNT];
    char name[256];
};
struct rd_cg_tree {
    lck_mtx_t lock;
    uint64_t next_id,mount_epoch;
    unsigned mounts;
    struct rd_cg_group *groups;
};
struct rd_cg_tree *rd_cg_tree_get(struct rd_linux_domain *);
void rd_cg_tree_destroy(struct rd_cg_tree *);
/* Callers hold tree->lock when examining or changing group membership. */
int rd_cg_members(struct rd_linux_domain *,proc_t,uint64_t,bool,char *,size_t,bool *);
int rd_cg_attach(struct rd_linux_domain *,struct proc *,uint64_t,bool *);
uint64_t rd_cg_process_group(struct proc *);
int rd_cg_process_path(struct proc *,char *,size_t);
void rd_cg_mark_exit(struct proc *);
int rd_cg_cpu_stat(struct rd_linux_domain *,struct rd_cg_group *,char *,size_t);
void rd_cg_drop_locked(struct rd_cg_tree *,unsigned);
int rd_cg_thread_charge(proc_t);
void rd_cg_thread_uncharge(proc_t);
#define RD_CG_PIDS_UNLIMITED UINT64_MAX
/* Membership edits hold tree->lock before the native-domain spin lock. */
struct rd_cg_tree *rd_cg_membership_lock(struct rd_linux_domain *);
void rd_cg_membership_unlock(struct rd_cg_tree *);
bool rd_cg_membership_change_locked(struct rd_cg_tree *,uint64_t,uint64_t);
void rd_cg_membership_notify(struct rd_linux_domain *,bool);
#endif
