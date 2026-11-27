/* Private, VMAPPLE experiment. Per-task CPU ledgers remain native and separate;
 * the canonical pmap keeps its original memory ledger and owning task alive. */
static LCK_GRP_DECLARE(rd_vfork_group,"rdxnu_vfork");
static LCK_MTX_DECLARE(rd_vfork_lock,&rd_vfork_group);
struct rd_vfork_link {
    struct rd_vfork_link *next;
    task_t owner,borrower;
    thread_t parent;
    vm_map_t map;
    bool attached,done,parent_done,owner_terminated;
};
static struct rd_vfork_link *rd_vfork_links;
uint64_t rd_linux_vfork_live;

bool rd_linux_vfork_borrowed(task_t task)
{
    bool found=false;lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next)
        if(r->borrower==task&&r->map==task->map){found=true;break;}
    lck_mtx_unlock(&rd_vfork_lock);return found;
}
void *rd_linux_vfork_begin(task_t task)
{
    struct rd_vfork_link *r=kalloc_type(struct rd_vfork_link,Z_WAITOK|Z_ZERO);
    if(!r)return NULL;
    task_lock(task);
    bool allowed=task==current_task()&&task->active&&!task->halting&&task->thread_count==1;
    if(allowed){r->map=task->map;vm_map_reference(r->map);task_reference(task);}
    task_unlock(task);
    if(!allowed){kfree_type(struct rd_vfork_link,r);return NULL;}
    r->owner=task;r->parent=current_thread();
    lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *old=rd_vfork_links;old;old=old->next)
        if(old->borrower==task||(old->parent==r->parent&&!old->parent_done))allowed=false;
    if(allowed){r->next=rd_vfork_links;rd_vfork_links=r;os_atomic_inc(&rd_linux_vfork_live,relaxed);}
    lck_mtx_unlock(&rd_vfork_lock);
    if(!allowed){vm_map_deallocate(r->map);task_deallocate(task);kfree_type(struct rd_vfork_link,r);return NULL;}
    return r;
}
/* Called only in task_create_internal's inherit-memory branch, before the new
 * task becomes visible or acquires threads. No COW map is created. */
static vm_map_t rd_linux_vfork_map(task_t owner,task_t borrower)
{
    vm_map_t map=VM_MAP_NULL;lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next){
        if(r->owner==owner&&r->parent==current_thread()&&!r->parent_done&&!r->borrower){
            map=r->map;vm_map_reference(map);r->borrower=borrower;r->attached=true;break;
        }
    }
    lck_mtx_unlock(&rd_vfork_lock);return map;
}
static void rd_vfork_dispose(struct rd_vfork_link *r)
{
    vm_map_deallocate(r->map);task_deallocate(r->owner);
    kfree_type(struct rd_vfork_link,r);os_atomic_dec(&rd_linux_vfork_live,relaxed);
}
static bool rd_vfork_unlink_locked(struct rd_vfork_link *r)
{
    if(!r->parent_done||r->borrower)return false;
    struct rd_vfork_link **p=&rd_vfork_links;while(*p&&*p!=r)p=&(*p)->next;
    assert(*p==r);*p=r->next;return true;
}
void rd_linux_vfork_end(void *token,bool failed)
{
    struct rd_vfork_link *r=token;lck_mtx_lock(&rd_vfork_lock);
    if(failed&&!r->borrower)r->done=true;
    while(!r->done){
        assert_wait((event_t)&r->done,THREAD_UNINT);
        lck_mtx_unlock(&rd_vfork_lock);thread_block(THREAD_CONTINUE_NULL);
        lck_mtx_lock(&rd_vfork_lock);
    }
    r->parent_done=true;bool dispose=rd_vfork_unlink_locked(r);
    lck_mtx_unlock(&rd_vfork_lock);if(dispose)rd_vfork_dispose(r);
}
/* Both task halt on committed exec and task termination detach the borrower.
 * Owner termination is deferred while any child can still access the map. */
static bool rd_linux_vfork_terminate_map(task_t task)
{
    bool handled=false;vm_map_t terminate=VM_MAP_NULL;
    lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next){
        if(r->borrower==task&&r->map==task->map){
            handled=true;r->attached=false;r->done=true;
            if(r->owner_terminated){terminate=r->map;vm_map_reference(terminate);r->owner_terminated=false;}
            thread_wakeup((event_t)&r->done);break;
        }
    }
    if(!handled){
        for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next)
            if(r->owner==task&&!r->done){r->owner_terminated=true;handled=true;}
    }
    lck_mtx_unlock(&rd_vfork_lock);
    if(terminate){vm_map_terminate(terminate);vm_map_deallocate(terminate);}
    return handled;
}
/* The borrower keeps its map reference through final native teardown. Its
 * weak registry key is removed before the task allocation can be recycled. */
static void rd_linux_vfork_task_free(task_t task)
{
    struct rd_vfork_link *dispose=NULL;lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next){
        if(r->borrower==task){
            assert(!r->attached&&r->done);r->borrower=TASK_NULL;
            if(rd_vfork_unlink_locked(r))dispose=r;break;
        }
    }
    lck_mtx_unlock(&rd_vfork_lock);if(dispose)rd_vfork_dispose(dispose);
}
