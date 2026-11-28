/* Linux saved-ID transitions committed as one native kauth credential update.
 * The shim's saved-ID and no-partial-mutation contracts carry over; its
 * userspace identity shadow does not. XNU owns IDs, tokens, MAC checks,
 * process accounting, set-id taint and filesystem authorization. */
_Static_assert(KAUTH_UID_NONE==KAUTH_GID_NONE,"reserved native identity differs");
static bool rd_identity_member(uint32_t value,const uint32_t old[3])
{return value==old[0]||value==old[1]||value==old[2];}
static int rd_identity_next(const uint32_t old[3],uint32_t next[3],
    const uint32_t requested[3],unsigned kind,bool privileged)
{
    memcpy(next,old,3*sizeof(uint32_t));
    if(!kind){
        uint32_t value=requested[0];
        if(!privileged&&value!=old[0]&&value!=old[2])return EPERM;
        next[1]=value;if(privileged)next[0]=next[2]=value;
    }else if(kind==1){
        uint32_t real=requested[0],effective=requested[1];
        if(!privileged&&((real!=UINT32_MAX&&real!=old[0]&&real!=old[1])||
            (effective!=UINT32_MAX&&!rd_identity_member(effective,old))))return EPERM;
        if(real!=UINT32_MAX)next[0]=real;
        if(effective!=UINT32_MAX)next[1]=effective;
        if(real!=UINT32_MAX||(effective!=UINT32_MAX&&effective!=old[0]))next[2]=next[1];
    }else{
        for(unsigned i=0;i<3;i++)if(requested[i]!=UINT32_MAX){
            if(!privileged&&!rd_identity_member(requested[i],old))return EPERM;
            next[i]=requested[i];
        }
    }
    return 0;
}
int rd_linux_setidentity(proc_t p,uint64_t nr,uint32_t a,uint32_t b,uint32_t c)
{
    bool user=nr==145||nr==146||nr==147;
    unsigned kind=(nr==144||nr==146)?0:((nr==143||nr==145)?1:2);
    uint32_t requested[3]={a,b,c};
    if(!kind&&a==UINT32_MAX)return EINVAL;
    for(unsigned i=0;i<(kind==2?3:(kind==1?2:1));i++)
        if(requested[i]!=(uint32_t)-1&&requested[i]==(uint32_t)KAUTH_UID_NONE)return ENOTSUP;
    if(kind&&a==UINT32_MAX&&b==UINT32_MAX&&(kind==1||c==UINT32_MAX))return 0;
    struct rd_linux_proc_state *state=p->p_stats->ps_rd_linux;if(!state)return ENOTSUP;
    gid_t groups[NGROUPS]={};unsigned count;
    lck_mtx_lock(&state->heap_lock);bool valid=state->groups_valid;count=state->group_count;
    if(valid)memcpy(groups,state->groups,count*sizeof(gid_t));lck_mtx_unlock(&state->heap_lock);
    if(!valid){
        kauth_cred_t cred=kauth_cred_proc_ref(p);posix_cred_t pc=posix_cred_get(cred);
        count=pc->cr_ngroups;memcpy(groups,pc->cr_groups,count*sizeof(gid_t));kauth_cred_unref(&cred);
    }
    const uint32_t *request=requested;const gid_t *supplementary=groups;
    __block int error=0;__block uid_t old_real=0,new_real=0;
    /* Serialize with native UID accounting. No heap/sidecar lock is held
     * during kauth's MAC/token/pdeath callbacks or its optimistic retries. */
    lck_mtx_lock(&setuid_lock);
    bool changed=kauth_cred_proc_update(p,PROC_SETTOKEN_SETUGID,
        ^bool(kauth_cred_t parent,kauth_cred_t model){
            posix_cred_t pc=posix_cred_get(parent);
            uint32_t old[3],next[3];
            if(user){old[0]=pc->cr_ruid;old[1]=pc->cr_uid;old[2]=pc->cr_svuid;}
            else{old[0]=pc->cr_rgid;old[1]=pc->cr_gid;old[2]=pc->cr_svgid;}
            old_real=pc->cr_ruid;new_real=old_real;
            error=rd_identity_next(old,next,request,kind,rd_linux_cap_authorize(parent,user?0x80U:0x40U));
            if(error||!memcmp(old,next,sizeof(old)))return false;
            /* Reserve one native group slot for effective gid. Never silently
             * lose a supplementary membership when the primary gid changes. */
            if(count>=NGROUPS){error=ENOTSUP;return false;}
#if CONFIG_MACF
            if(user){
                error=kind?mac_proc_check_setreuid(p,parent,next[0],next[1]):mac_proc_check_setuid(p,parent,next[1]);
                if(!error&&kind==2&&next[2]!=old[2])error=mac_proc_check_setuid(p,parent,next[2]);
            }else{
                error=kind?mac_proc_check_setregid(p,parent,next[0],next[1]):mac_proc_check_setgid(p,parent,next[1]);
                if(!error&&kind==2&&next[2]!=old[2])error=mac_proc_check_setgid(p,parent,next[2]);
            }
            if(error)return false;
#endif
            bool updated;
            if(user){new_real=next[0];updated=kauth_cred_model_setresuid(model,next[0],next[1],next[2],KAUTH_UID_NONE);
                if(updated)rd_linux_cap_change_uid(parent,model,old,next);}
            else updated=kauth_cred_model_setresgid(model,next[0],next[1],next[2]);
            gid_t native[NGROUPS]={};native[0]=user?pc->cr_gid:next[1];memcpy(native+1,supplementary,count*sizeof(gid_t));
            updated|=kauth_cred_model_setgroups(model,native,count+1,KAUTH_UID_NONE);
            return updated;
        });
    if(changed&&user&&old_real!=new_real&&!proc_has_persona(p)){
        (void)chgproccnt(new_real,1);(void)chgproccnt(old_real,-1);
    }
    lck_mtx_unlock(&setuid_lock);
    if(!error){
        lck_mtx_lock(&state->heap_lock);state->group_count=count;state->groups_valid=true;
        memcpy(state->groups,groups,count*sizeof(gid_t));lck_mtx_unlock(&state->heap_lock);
    }
    return error;
}
