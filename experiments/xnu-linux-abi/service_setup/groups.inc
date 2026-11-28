/* Native credentials enforce membership; the Linux view keeps supplementary
 * groups separate from Darwin's effective-group slot. No memberd lookup. */
#include <kern/rdxnu_linux_state.h>
_Static_assert(NGROUPS<=16,"Linux credential sidecar capacity must cover native groups");
unsigned rd_linux_groups_snapshot(proc_t p,gid_t groups[NGROUPS])
{
    struct rd_linux_proc_state *s=p->p_stats?p->p_stats->ps_rd_linux:NULL;
    if(s){
        lck_mtx_lock(&s->heap_lock);
        bool valid=s->groups_valid;
        unsigned count=s->group_count;
        if(valid)memcpy(groups,s->groups,count*sizeof(gid_t));
        lck_mtx_unlock(&s->heap_lock);
        if(valid)return count;
    }
    /* Every existing native group is a supplementary membership until
     * the Linux personality owns an explicit group list. */
    kauth_cred_t cred=kauth_cred_get_with_ref();
    posix_cred_t pc=posix_cred_get(cred);
    unsigned count=pc->cr_ngroups;
    memcpy(groups,pc->cr_groups,count*sizeof(gid_t));
    kauth_cred_unref(&cred);
    return count;
}

int rd_linux_groups(proc_t p,bool setting,int count,user_addr_t address,int32_t *result)
{
    struct rd_linux_proc_state *s=p->p_stats->ps_rd_linux;
    if(!s)return ENOTSUP;
    gid_t groups[NGROUPS]={};unsigned n=0;int error=0;
    if(setting){
        if(!rd_linux_cap_authorize(kauth_cred_get(),0x40U))return EPERM;
        if(count<0||count>65536)return EINVAL;
        /* Reserve one native slot for the effective gid. Larger Linux group
         * lists need a native authorization backend that can represent them. */
        if(count>NGROUPS-1)return ENOTSUP;
        n=(unsigned)count;if(n&&(error=copyin(address,groups,n*sizeof(gid_t))))return error;
        for(unsigned i=0;i<n;i++){
            if(groups[i]==UINT32_MAX)return EINVAL;
            if(groups[i]==KAUTH_GID_NONE)return ENOTSUP;
            gid_t v=groups[i];unsigned j=i;
            while(j&&groups[j-1]>v){groups[j]=groups[j-1];j--;}groups[j]=v;
        }
        gid_t native[NGROUPS]={};native[0]=kauth_cred_getgid(kauth_cred_get());
        memcpy(native+1,groups,n*sizeof(gid_t));
        error=setgroups_internal(p,n+1,native,KAUTH_UID_NONE);
        if(error)return error;
        lck_mtx_lock(&s->heap_lock);s->group_count=n;s->groups_valid=true;
        memcpy(s->groups,groups,n*sizeof(gid_t));lck_mtx_unlock(&s->heap_lock);
        *result=0;return 0;
    }
    if(count<0)return EINVAL;
    n=rd_linux_groups_snapshot(p,groups);
    if(count&&count<(int)n)return EINVAL;
    if(count&&n)error=copyout(groups,address,n*sizeof(gid_t));
    if(!error)*result=(int32_t)n;return error;
}
