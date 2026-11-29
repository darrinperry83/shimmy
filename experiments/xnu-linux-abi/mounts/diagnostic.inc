/* Capture only scalar mount operation flags, without paths or user pointers.
 * Successful I/O does not call this recorder. */
struct rd_mount_error { uint64_t sequence,domain,pid,nr,flags;int64_t result; };
struct rd_mount_error_ring {uint64_t sequence;struct rd_mount_error entries[128];};
static struct rd_mount_error_ring rd_mount_errors;
static LCK_GRP_DECLARE(rd_mount_error_group,"rd_mount_errors");
static LCK_SPIN_DECLARE(rd_mount_error_lock,&rd_mount_error_group);
void rd_linux_mount_error(proc_t p,uint64_t nr,int64_t result,uint64_t flags)
{
    uint64_t domain=rd_linux_domain_id(p);
    if(!domain)return;
    lck_spin_lock(&rd_mount_error_lock);
    uint64_t sequence=++rd_mount_errors.sequence;
    rd_mount_errors.entries[(sequence-1)%128]=(struct rd_mount_error){
        .sequence=sequence,.domain=domain,.pid=(uint64_t)proc_getpid(p),
        .nr=nr,.flags=flags,.result=result
    };
    lck_spin_unlock(&rd_mount_error_lock);
}
static int rd_mount_errors_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1,arg2,oidp)
    if(!req->p||kauth_cred_getuid(kauth_cred_get())!=0)return EPERM;
    struct rd_mount_error_ring *snapshot=kalloc_type(struct rd_mount_error_ring,Z_WAITOK|Z_ZERO);
    if(!snapshot)return ENOMEM;
    char *text=kalloc_data(16384,Z_WAITOK|Z_ZERO);
    if(!text){kfree_type(struct rd_mount_error_ring,snapshot);return ENOMEM;}
    lck_spin_lock(&rd_mount_error_lock);*snapshot=rd_mount_errors;lck_spin_unlock(&rd_mount_error_lock);
    uint64_t trace=os_atomic_load(&rd_mount_trace,relaxed);
    size_t used=snprintf(text,16384,"MOUNT_BATCH_TRACE step=%u errno=%u\n",(unsigned)(trace>>32),(unsigned)trace);
    uint64_t first=snapshot->sequence>128?snapshot->sequence-127:1;
    for(uint64_t sequence=first;sequence<=snapshot->sequence&&used<16384;sequence++){
        const struct rd_mount_error *e=&snapshot->entries[(sequence-1)%128];
        int bytes=snprintf(text+used,16384-used,"MOUNT_ABI_ERROR seq=%llu domain=%llu native_pid=%llu nr=%llu result=%lld flags=%#llx\n",
            e->sequence,e->domain,e->pid,e->nr,e->result,e->flags);
        if(bytes<0||(size_t)bytes>=16384-used){used=16383;break;}used+=(size_t)bytes;
    }
    int error=SYSCTL_OUT(req,text,used+1);
    kfree_data(text,16384);kfree_type(struct rd_mount_error_ring,snapshot);return error;
}
SYSCTL_PROC(_kern,OID_AUTO,rdxnu_mount_errors,CTLTYPE_STRING|CTLFLAG_RD|CTLFLAG_LOCKED,
    0,0,rd_mount_errors_sysctl,"A","Root-only Linux mount batch errors");
