/* Included by kern_sig.c after the owned native-domain index. Native fork,
 * exit and exec identities remain authoritative; no PID is created here. */
static LCK_GRP_DECLARE(rd_cg_group_lock,"rd_linux_cgroup");
static struct rd_cg_cpu_time rd_cg_cpu_sample(proc_t);
static void rd_cg_cpu_charge(struct rd_cg_tree *,struct rd_linux_domain_binding *,struct rd_cg_cpu_time);
static struct rd_cg_group *rd_cg_find(struct rd_cg_tree *tree,uint64_t id)
{
    for(unsigned i=0;i<RD_CG_CAPACITY;i++)if(tree->groups[i].used&&tree->groups[i].id==id)return &tree->groups[i];
    return NULL;
}
static bool rd_cg_below(struct rd_cg_tree *tree,unsigned slot,unsigned ancestor)
{
    for(unsigned steps=0;steps<RD_CG_CAPACITY;steps++){
        if(slot==ancestor)return true;
        if(slot>=RD_CG_CAPACITY||!tree->groups[slot].used||!slot)return false;
        slot=(unsigned)tree->groups[slot].parent;
    }
    return false;
}
void rd_cg_drop_locked(struct rd_cg_tree *tree,unsigned slot)
{
    for(;;){
        struct rd_cg_group *group=&tree->groups[slot];assert(group->references);
        group->references--;if(!slot||!group->removed||group->references)return;
        unsigned parent=(unsigned)group->parent;memset(group,0,sizeof(*group));slot=parent;
    }
}
static int rd_cg_pids_check_locked(struct rd_cg_tree *tree,uint64_t slot)
{
    if(!tree)return 0;
    for(;slot;slot=tree->groups[slot].parent){
        struct rd_cg_group *group=&tree->groups[slot];
        if(!tree->groups[group->parent].pids_subtree||group->pids_current<group->pids_limit)continue;
        group->pids_events_local++;
        for(;slot;slot=tree->groups[slot].parent)tree->groups[slot].pids_events++;
        return EAGAIN;
    }
    return 0;
}
static void rd_cg_tasks_move_locked(struct rd_cg_tree *tree,uint64_t old,uint64_t next,uint64_t tasks)
{
    if(!tree||old==next)return;
    for(unsigned pass=0;pass<2;pass++){
        uint64_t slot=pass?next:old,other=pass?old:next;
        for(;slot<RD_CG_CAPACITY;slot=tree->groups[slot].parent){
            struct rd_cg_group *group=&tree->groups[slot];
            if(other>=RD_CG_CAPACITY||!rd_cg_below(tree,(unsigned)other,(unsigned)slot)){
                if(pass){
                    group->pids_current+=tasks;
                    if(group->pids_current>group->pids_peak)group->pids_peak=group->pids_current;
                }else{
                    assert(group->pids_current>=tasks);
                    group->pids_current-=tasks;
                }
            }
            if(!slot)break;
        }
    }
}
int rd_cg_thread_charge(proc_t p)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);if(!domain)return 0;
    struct rd_cg_tree *tree=rd_cg_membership_lock(domain);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    int error=entry&&entry->alive?rd_cg_pids_check_locked(tree,entry->cgroup):ESRCH;
    if(!error){entry->tasks++;rd_cg_tasks_move_locked(tree,UINT64_MAX,entry->cgroup,1);}
    rd_cg_membership_unlock(tree);rd_linux_domain_release(domain);return error;
}
void rd_cg_thread_uncharge(proc_t p)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);if(!domain)return;
    struct rd_cg_tree *tree=rd_cg_membership_lock(domain);
    struct rd_linux_domain_binding *entry=rd_domain_binding_locked(proc_uniqueid(p));
    if(entry){
        assert(entry->tasks>1);
        entry->tasks--;rd_cg_tasks_move_locked(tree,entry->cgroup,UINT64_MAX,1);
    }
    rd_cg_membership_unlock(tree);rd_linux_domain_release(domain);
}
/* A tree can be published while a native fork is allocating its binding.
 * Recheck after taking the locks, preserving tree -> membership lock order. */
struct rd_cg_tree *rd_cg_membership_lock(struct rd_linux_domain *domain)
{
    for(;;){
        lck_spin_lock(&rd_linux_domain_lock);struct rd_cg_tree *tree=domain->cgroup;
        if(!tree)return NULL;
        lck_spin_unlock(&rd_linux_domain_lock);lck_mtx_lock(&tree->lock);
        lck_spin_lock(&rd_linux_domain_lock);
        if(domain->cgroup==tree)return tree;
        lck_spin_unlock(&rd_linux_domain_lock);if(tree)lck_mtx_unlock(&tree->lock);
    }
}
void rd_cg_membership_unlock(struct rd_cg_tree *tree)
{lck_spin_unlock(&rd_linux_domain_lock);if(tree)lck_mtx_unlock(&tree->lock);}
bool rd_cg_membership_change_locked(struct rd_cg_tree *tree,uint64_t old,uint64_t next)
{
    if(!tree||old==next)return false;bool changed=false;
    for(unsigned pass=0;pass<2;pass++){
        uint64_t slot=pass?next:old,other=pass?old:next;
        for(unsigned depth=0;slot<RD_CG_CAPACITY&&depth<RD_CG_CAPACITY;depth++){
            struct rd_cg_group *group=&tree->groups[slot];assert(group->used);
            if(other>=RD_CG_CAPACITY||!rd_cg_below(tree,(unsigned)other,(unsigned)slot)){
                bool was=group->population!=0;
                if(pass)group->population++;else{assert(group->population);group->population--;}
                if(was!=(group->population!=0)){group->event_generation++;changed=true;}
            }
            if(!slot)break;slot=group->parent;
        }
    }
    return changed;
}
void rd_cg_membership_notify(struct rd_linux_domain *domain,bool changed)
{
#ifdef RDXNU_CGROUP_INOTIFY
    if(changed)rd_linux_inotify_cgroup_changed(domain);
#else
    (void)domain;(void)changed;
#endif
}
void rd_cg_tree_destroy(struct rd_cg_tree *tree)
{
    if(!tree)return;
    lck_mtx_destroy(&tree->lock,&rd_cg_group_lock);
    kfree_data(tree->groups,RD_CG_CAPACITY*sizeof(*tree->groups));kfree_type(struct rd_cg_tree,tree);
}
struct rd_cg_tree *rd_cg_tree_get(struct rd_linux_domain *domain)
{
    lck_spin_lock(&rd_linux_domain_lock);struct rd_cg_tree *tree=domain->cgroup;
    lck_spin_unlock(&rd_linux_domain_lock);if(tree)return tree;
    struct rd_cg_tree *fresh=kalloc_type(struct rd_cg_tree,Z_WAITOK|Z_ZERO);
    if(!fresh)return NULL;
    fresh->groups=kalloc_data(RD_CG_CAPACITY*sizeof(*fresh->groups),Z_WAITOK|Z_ZERO);
    if(!fresh->groups){kfree_type(struct rd_cg_tree,fresh);return NULL;}
    lck_mtx_init(&fresh->lock,&rd_cg_group_lock,LCK_ATTR_NULL);
    fresh->next_id=1;fresh->groups[0]=(struct rd_cg_group){.used=true,.references=1,.pids_limit=RD_CG_PIDS_UNLIMITED};
    lck_spin_lock(&rd_linux_domain_lock);tree=domain->cgroup;
    if(!tree){
        /* Before the first tree exists, every native binding is in root. */
        for(unsigned bucket=0;bucket<128;bucket++){
            struct rd_linux_domain_binding *entry;
            LIST_FOREACH(entry,&rd_linux_domain_bindings[bucket],link)if(entry->domain==domain){
                fresh->groups[0].population+=entry->alive;
                fresh->groups[0].references++;
                fresh->groups[0].pids_current+=entry->tasks;
            }
        }
        fresh->groups[0].pids_peak=fresh->groups[0].pids_current;
        domain->cgroup=fresh;tree=fresh;fresh=NULL;
    }
    lck_spin_unlock(&rd_linux_domain_lock);rd_cg_tree_destroy(fresh);return tree;
}
int rd_cg_members(struct rd_linux_domain *domain,proc_t observer,uint64_t group,bool recursive,char *text,size_t capacity,bool *populated)
{
    size_t used=0;*populated=false;bool included[RD_CG_CAPACITY]={};
    struct rd_cg_group *selected=rd_cg_find(domain->cgroup,group);if(!selected)return ENOENT;
    unsigned ancestor=(unsigned)(selected-domain->cgroup->groups);
    /* Walk hierarchy metadata before taking the short native membership lock. */
    for(unsigned slot=0;slot<RD_CG_CAPACITY;slot++)if(domain->cgroup->groups[slot].used)
        included[slot]=recursive?rd_cg_below(domain->cgroup,slot,ancestor):slot==ancestor;
    lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *reader=observer?rd_domain_binding_locked(proc_uniqueid(observer)):NULL;
    struct rd_pidns *view=reader?reader->pid_ns:NULL;
    for(unsigned bucket=0;bucket<128;bucket++){
        struct rd_linux_domain_binding *entry;
        LIST_FOREACH(entry,&rd_linux_domain_bindings[bucket],link){
            if(entry->domain!=domain||!entry->alive||
               (entry->cgroup>=RD_CG_CAPACITY||!included[entry->cgroup]))continue;
            *populated=true;
            if(text){pid_t pid=rd_pidns_project_locked(domain,view,entry);
                if(!pid)continue;
                int written=snprintf(text+used,capacity-used,"%d\n",pid);
                if(written<0||(size_t)written>=capacity-used){lck_spin_unlock(&rd_linux_domain_lock);return EOVERFLOW;}
                used+=(size_t)written;}
        }
    }
    lck_spin_unlock(&rd_linux_domain_lock);return 0;
}
int rd_cg_attach(struct rd_linux_domain *domain,struct proc *target,uint64_t group,bool *changed)
{
    struct rd_cg_group *selected=rd_cg_find(domain->cgroup,group);if(!selected)return ENOENT;
    uint64_t slot=(uint64_t)(selected-domain->cgroup->groups);
    struct rd_cg_cpu_time cpu=rd_cg_cpu_sample(target);
    *changed=false;int error=ESRCH;lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry;uint64_t identity=proc_uniqueid(target);
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)
        if(entry->identity==identity&&entry->domain==domain&&entry->alive){
            if(entry->cgroup!=slot){
                if(slot&&selected->pids_subtree){error=EBUSY;break;}
                rd_cg_cpu_charge(domain->cgroup,entry,cpu);
                *changed=rd_cg_membership_change_locked(domain->cgroup,entry->cgroup,slot);
                rd_cg_tasks_move_locked(domain->cgroup,entry->cgroup,slot,entry->tasks);
                rd_cg_drop_locked(domain->cgroup,(unsigned)entry->cgroup);
                selected->references++;
                entry->cgroup=slot;
            }
            error=0;break;
        }
    lck_spin_unlock(&rd_linux_domain_lock);return error;
}
uint64_t rd_cg_process_group(struct proc *p)
{
    uint64_t group=0,identity=proc_uniqueid(p);lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry;
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)if(entry->identity==identity){group=entry->cgroup;break;}
    lck_spin_unlock(&rd_linux_domain_lock);return group;
}
void rd_cg_mark_exit(struct proc *p)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);if(!domain)return;
    struct rd_cg_tree *tree=rd_cg_membership_lock(domain);bool changed=false;
    struct rd_cg_cpu_time cpu={};
    if(tree){
        lck_spin_unlock(&rd_linux_domain_lock);
        cpu=rd_cg_cpu_sample(p);
        lck_spin_lock(&rd_linux_domain_lock);
    }
    uint64_t identity=proc_uniqueid(p);struct rd_linux_domain_binding *entry;
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)
        if(entry->identity==identity&&entry->alive){
            if(tree)rd_cg_cpu_charge(tree,entry,cpu);
            changed=rd_cg_membership_change_locked(tree,entry->cgroup,UINT64_MAX);entry->alive=false;break;
        }
    rd_cg_membership_unlock(tree);rd_cg_membership_notify(domain,changed);rd_linux_domain_release(domain);
}
int rd_cg_process_path(struct proc *p,char *text,size_t capacity)
{
    struct rd_linux_domain *domain=rd_linux_domain_hold(p);if(!domain)return ESRCH;
    struct rd_cg_tree *tree=rd_cg_tree_get(domain);if(!tree){rd_linux_domain_release(domain);return ENOMEM;}
    unsigned count=0;size_t used=0;int error=0;
    if(!capacity){rd_linux_domain_release(domain);return EOVERFLOW;}
    text[0]=0;lck_mtx_lock(&tree->lock);uint64_t slot=rd_cg_process_group(p);
    while(slot&&count++<RD_CG_CAPACITY){
        if(slot>=RD_CG_CAPACITY||!tree->groups[slot].used){error=ENOENT;break;}
        struct rd_cg_group *group=&tree->groups[slot];size_t length=strlen(group->name);
        if(used+length+1>=capacity){error=ENAMETOOLONG;break;}
        memmove(text+length+1,text,used+1);text[0]='/';memcpy(text+1,group->name,length);used+=length+1;
        slot=group->parent;
    }
    if(!error&&slot)error=EINVAL;
    if(!error&&!used){if(capacity<2)error=EOVERFLOW;else strlcpy(text,"/",capacity);}
    lck_mtx_unlock(&tree->lock);rd_linux_domain_release(domain);return error;
}
