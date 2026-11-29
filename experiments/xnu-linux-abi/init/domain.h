/* Owned domain metadata; native proc/task/thread offsets stay unchanged.
 * Native IDs remain in use at this checkpoint. This is not PID namespace ABI. */
#include <os/refcnt.h>
#include <sys/queue.h>
#define RD_LINUX_HOSTNAME_SIZE 65
#define RD_CLONE_NEWUTS 0x04000000ULL
struct rd_utsns;
struct rd_mntns {
    os_refcnt_t refs;
    void (*destroy)(struct rd_mntns *);
};
struct rd_mntns *rd_linux_mntns_hold(proc_t);
void rd_linux_mntns_release(struct rd_mntns *);
int rd_linux_mntns_replace(proc_t,struct rd_mntns *,struct rd_mntns *);
struct rd_linux_domain {
    os_refcnt_t references;
    uint64_t identity;
    pid_t leader_pid;
    uint32_t closing;
    struct rd_cg_tree *cgroup;
    struct fileglob *console_file;
    struct ifnet *network_interface;
    uint64_t network_generation;
    LIST_ENTRY(rd_linux_domain) network_owner;
    char *command_line;
    size_t command_line_length;
    struct rd_utsns *uts;
};
struct rd_linux_domain *rd_linux_domain_hold(struct proc *);
void rd_linux_domain_release(struct rd_linux_domain *);
uint64_t rd_linux_domain_id(struct proc *);
uint64_t rd_linux_domain_network_id(struct proc *);
struct ifnet *rd_linux_domain_network_interface(struct rd_linux_domain *,uint64_t *);
struct rd_linux_domain *rd_linux_domain_console(struct proc *,dev_t *);
int rd_linux_domain_cmdline(struct rd_linux_domain *,char *,size_t,size_t *);
void rd_linux_uts_names(proc_t,struct rd_linux_domain *,char *,char *);
int rd_linux_uts_authorize(proc_t);
int rd_linux_uts_set_name(proc_t,bool,const char [RD_LINUX_HOSTNAME_SIZE]);
int rd_linux_uts_unshare(proc_t);
int rd_linux_uts_join(proc_t,struct rd_utsns *);
struct rd_utsns *rd_linux_uts_hold(proc_t);
void rd_linux_uts_release(struct rd_utsns *);
uint64_t rd_linux_uts_ino(struct rd_utsns *);
bool rd_linux_domain_same(struct proc *,struct proc *);
bool rd_linux_domain_leader(struct proc *);
bool rd_linux_domain_closing(struct proc *);
bool rd_linux_domain_target(struct proc *,struct proc *);
void rd_linux_domain_exit(struct proc *);
int rd_linux_domain_inherit(struct proc *,struct proc *,bool);
bool rd_linux_uts_clone_requested(struct proc *);
void rd_linux_domain_forget(struct proc *);
