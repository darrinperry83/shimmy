/* Included by kern_sig.c after the owned native-domain index. Native fork,
 * exit and exec identities remain authoritative; no PID is created here. */
static LCK_GRP_DECLARE(rd_cg_group_lock,"rd_linux_cgroup");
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
    fresh->next_id=1;fresh->groups[0]=(struct rd_cg_group){.used=true,.mode=0755,.references=1};
    lck_spin_lock(&rd_linux_domain_lock);tree=domain->cgroup;
    if(!tree){domain->cgroup=fresh;tree=fresh;fresh=NULL;}
    lck_spin_unlock(&rd_linux_domain_lock);rd_cg_tree_destroy(fresh);return tree;
}
int rd_cg_members(struct rd_linux_domain *domain,uint64_t group,bool recursive,char *text,size_t capacity,bool *populated)
{
    size_t used=0;*populated=false;bool included[RD_CG_CAPACITY]={};
    struct rd_cg_group *selected=rd_cg_find(domain->cgroup,group);if(!selected)return ENOENT;
    unsigned ancestor=(unsigned)(selected-domain->cgroup->groups);
    /* Walk hierarchy metadata before taking the short native membership lock. */
    for(unsigned slot=0;slot<RD_CG_CAPACITY;slot++)if(domain->cgroup->groups[slot].used)
        included[slot]=recursive?rd_cg_below(domain->cgroup,slot,ancestor):slot==ancestor;
    lck_spin_lock(&rd_linux_domain_lock);
    for(unsigned bucket=0;bucket<128;bucket++){
        struct rd_linux_domain_binding *entry;
        LIST_FOREACH(entry,&rd_linux_domain_bindings[bucket],link){
            if(entry->domain!=domain||!entry->alive||
               (entry->cgroup>=RD_CG_CAPACITY||!included[entry->cgroup]))continue;
            *populated=true;
            if(text){int written=snprintf(text+used,capacity-used,"%d\n",entry->pid==domain->leader_pid?1:entry->pid);
                if(written<0||(size_t)written>=capacity-used){lck_spin_unlock(&rd_linux_domain_lock);return EOVERFLOW;}
                used+=(size_t)written;}
        }
    }
    lck_spin_unlock(&rd_linux_domain_lock);return 0;
}
int rd_cg_attach(struct rd_linux_domain *domain,struct proc *target,uint64_t group)
{
    struct rd_cg_group *selected=rd_cg_find(domain->cgroup,group);if(!selected)return ENOENT;
    uint64_t slot=(uint64_t)(selected-domain->cgroup->groups);
    int error=ESRCH;lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry;uint64_t identity=proc_uniqueid(target);
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)
        if(entry->identity==identity&&entry->domain==domain&&entry->alive){entry->cgroup=slot;error=0;break;}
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
    uint64_t identity=proc_uniqueid(p);lck_spin_lock(&rd_linux_domain_lock);
    struct rd_linux_domain_binding *entry;
    LIST_FOREACH(entry,&rd_linux_domain_bindings[identity&127],link)
        if(entry->identity==identity){entry->alive=false;break;}
    lck_spin_unlock(&rd_linux_domain_lock);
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
