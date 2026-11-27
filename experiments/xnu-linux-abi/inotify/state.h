/* Optional mount-profile backend for owned cgroup.events watches. */
#define RDXNU_CGROUP_INOTIFY 1
struct vnode;
struct vfs_context;
int rd_linux_inotify_create(struct proc *,uint32_t,int32_t *);
int rd_linux_inotify_watch(struct proc *,int,user_addr_t,uint32_t,int32_t *);
int rd_linux_inotify_remove(struct proc *,int,int);
bool rd_linux_inotify_getfl(struct proc *,int,int64_t *);
void rd_linux_inotify_cgroup_changed(struct rd_linux_domain *);
void rd_linux_inotify_cgroup_unmount(struct rd_linux_domain *,uint64_t);
int rd_linux_inotify_cgroup_snapshot(struct vnode *,struct rd_linux_domain **,uint64_t *,uint64_t *,uint64_t *,struct vfs_context *);
