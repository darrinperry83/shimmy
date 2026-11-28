/* Linux proc stat layout over XNU process/task snapshots. Caller holds a live
 * proc reference, including across exec; no cached PID-to-process pointers. */
#include <sys/proc_info.h>
#include <sys/resourcevar.h>
#include <mach/mach_time.h>
int rd_linux_proc_snapshot(proc_t,struct proc_bsdinfo *,struct proc_taskinfo *);
static uint32_t rd_rt_tty_device(proc_t,dev_t);
static uint64_t rd_rt_stat_ticks(uint64_t absolute)
{uint64_t ns=0;absolutetime_to_nanoseconds(absolute,&ns);return ns/10000000;}
static int rd_rt_stat(proc_t observer,struct rd_linux_domain *domain,struct rd_pidns *view,
    proc_t p,char *out,size_t capacity)
{
    struct proc_bsdinfo b={};struct proc_taskinfo t={};
    int error=rd_linux_proc_snapshot(p,&b,&t);if(error)return -error;
    struct session *session=SESSION_NULL;struct pgrp *group=proc_pgrp(p,&session);
    pid_t sid=session?session->s_sid:0;
    if(group!=PGRP_NULL)pgrp_rele(group);
    uint64_t start=rd_rt_stat_ticks(p->p_stats->ps_start);
    struct rusage children;proc_lock(p);children=p->p_stats->p_cru;proc_unlock(p);
    uint64_t child_user=(uint64_t)children.ru_utime.tv_sec*100+(uint64_t)children.ru_utime.tv_usec/10000;
    uint64_t child_system=(uint64_t)children.ru_stime.tv_sec*100+(uint64_t)children.ru_stime.tv_usec/10000;
    char state=b.pbi_status==SZOMB?'Z':b.pbi_status==SSTOP?'T':
        b.pbi_status==SSLEEP?'S':b.pbi_status==SIDL?'I':'R';
    /* Native priority/flags have different meanings. The personality currently
     * supports normal Linux scheduling only (priority=20+nice, policy=0).
     * Native pageins are the backing-store fault approximation; faults minus
     * pageins are reported as minor faults. Address/tracing/signal bitmap and
     * block-I/O fields are not exported yet and remain zero. */
    uint64_t major_faults=(uint32_t)t.pti_pageins;
    uint64_t minor_faults=t.pti_faults>t.pti_pageins?(uint32_t)(t.pti_faults-t.pti_pageins):0;
    uint32_t tty=b.e_tdev==NODEV?0:rd_rt_tty_device(observer,b.e_tdev);
    pid_t foreground=tty?rd_pidns_number(domain,view,b.e_tpgid):-1;
    return snprintf(out,capacity,
        "%d (%s) %c %d %d %d %u %d 0 " /* fields 1..9 */
        "%llu %llu %llu %llu %llu %llu %llu %llu " /* 10..17 */
        "%d %d %d 0 %llu %llu %llu %llu " /* 18..25 */
        "0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n", /* 26..52 */
        rd_pidns_number(domain,view,proc_getpid(p)),b.pbi_comm,state,rd_pidns_parent_in_view(domain,view,p),
        rd_pidns_number(domain,view,b.pbi_pgid),rd_pidns_number(domain,view,sid),tty,foreground,
        minor_faults,(uint64_t)children.ru_minflt,major_faults,(uint64_t)children.ru_majflt,
        rd_rt_stat_ticks(t.pti_total_user),rd_rt_stat_ticks(t.pti_total_system),child_user,child_system,
        20+b.pbi_nice,b.pbi_nice,t.pti_threadnum,start,t.pti_virtual_size,
        t.pti_resident_size/PAGE_SIZE,(uint64_t)proc_limitgetcur(p,RLIMIT_RSS));
}
