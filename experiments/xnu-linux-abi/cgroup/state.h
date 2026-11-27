/* Hierarchy metadata over native domain members, never a second task table. */
#ifndef RDXNU_CGROUP_STATE_H
#define RDXNU_CGROUP_STATE_H
#define RD_CG_CAPACITY 1024
struct rd_cg_group {
    uint64_t id,parent,population,event_generation;
    bool used,removed;
    unsigned references;
    uid_t uid;
    gid_t gid;
    mode_t mode;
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
int rd_cg_members(struct rd_linux_domain *,uint64_t,bool,char *,size_t,bool *);
int rd_cg_attach(struct rd_linux_domain *,struct proc *,uint64_t,bool *);
uint64_t rd_cg_process_group(struct proc *);
int rd_cg_process_path(struct proc *,char *,size_t);
void rd_cg_mark_exit(struct proc *);
/* Membership edits hold tree->lock before the native-domain spin lock. */
struct rd_cg_tree *rd_cg_membership_lock(struct rd_linux_domain *);
void rd_cg_membership_unlock(struct rd_cg_tree *);
bool rd_cg_membership_change_locked(struct rd_cg_tree *,uint64_t,uint64_t);
void rd_cg_membership_notify(struct rd_linux_domain *,bool);
#endif
