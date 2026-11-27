/* Native host statistics projected into Linux's AArch64 sysinfo layout.
 * XNU owns VM accounting and clocks; no userspace counter cache is involved. */
#include <kern/host.h>
#include <mach/mach_host.h>
#include <mach/vm_statistics.h>
#include <sys/sysctl.h>
#include <vm/vm_compressor_backing_store_xnu.h>
int rd_linux_sysinfo(proc_t p,user_addr_t address)
{
    struct rd_linux_sysinfo_data {
        int64_t uptime;uint64_t loads[3],totalram,freeram,sharedram,bufferram,totalswap,freeswap;
        uint16_t procs,pad;uint32_t alignment;uint64_t totalhigh,freehigh;uint32_t mem_unit,reserved;
    } info={};
    _Static_assert(sizeof(info)==112,"Linux sysinfo ABI");
    _Static_assert(__builtin_offsetof(struct rd_linux_sysinfo_data,totalhigh)==88,"Linux sysinfo alignment");
    vm_statistics64_data_t stats={};mach_msg_type_number_t count=HOST_VM_INFO64_COUNT;
    if(host_statistics64(host_self(),HOST_VM_INFO64,(host_info64_t)&stats,&count)!=KERN_SUCCESS)return EIO;
    extern uint64_t max_mem;uint64_t nanoseconds=0;
    absolutetime_to_nanoseconds(mach_continuous_time(),&nanoseconds);
    info.uptime=(int64_t)(nanoseconds/1000000000ULL+(nanoseconds%1000000000ULL!=0));
    uint64_t scale=(uint64_t)averunnable.fscale;if(!scale)return EIO;
    for(unsigned i=0;i<3;i++)info.loads[i]=((uint64_t)os_atomic_load(&averunnable.ldavg[i],relaxed)*65536ULL)/scale;
    info.totalram=max_mem;info.freeram=(uint64_t)stats.free_count*PAGE_SIZE;info.mem_unit=1;
    info.totalswap=vm_swap_get_total_space();info.freeswap=MIN(info.totalswap,vm_swap_get_free_space());
    /* There is no Linux buffer pool or Linux NR_SHMEM accounting in XNU.
     * Those counters remain zero; they are not estimates of page cache or
     * shared mappings. ARM64 has no separate Linux HIGHMEM pool. */
    uint64_t processes=0;struct rd_linux_domain *domain=rd_linux_domain_hold(p);
    if(domain){lck_spin_lock(&rd_linux_domain_lock);
        for(unsigned bucket=0;bucket<128;bucket++){struct rd_linux_domain_binding *entry;
            LIST_FOREACH(entry,&rd_linux_domain_bindings[bucket],link)
                if(entry->domain==domain&&entry->alive)processes++;}
        lck_spin_unlock(&rd_linux_domain_lock);rd_linux_domain_release(domain);
    }else processes=(uint64_t)os_atomic_load(&nprocs,relaxed);
    info.procs=(uint16_t)MIN(processes,UINT16_MAX);
    return copyout(&info,address,sizeof(info));
}
