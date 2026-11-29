/* Private, VMAPPLE experiment. Per-task CPU ledgers remain native and separate;
 * the canonical pmap keeps its original memory ledger and owning task alive. */
static LCK_GRP_DECLARE(rd_vfork_group,"rdxnu_vfork");
static LCK_MTX_DECLARE(rd_vfork_lock,&rd_vfork_group);
struct rd_vfork_link {
    struct rd_vfork_link *next;
    task_t owner,borrower;
    thread_t parent;
    vm_map_t map;
    bool done,parent_done,owner_terminated;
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
    r->owner=task;r->parent=current_thread();
    task_lock(task);
    bool allowed=task==current_task()&&task->active&&!task->halting;
    if(allowed){
        /* Publish the reservation before task halt can mark the owner dead. */
        lck_mtx_lock(&rd_vfork_lock);
        for(struct rd_vfork_link *old=rd_vfork_links;old;old=old->next)
            if(old->borrower==task||(old->parent==r->parent&&!old->parent_done))allowed=false;
        if(allowed){
            r->map=task->map;vm_map_reference(r->map);task_reference(task);
            r->next=rd_vfork_links;rd_vfork_links=r;
            os_atomic_inc(&rd_linux_vfork_live,relaxed);
        }
        lck_mtx_unlock(&rd_vfork_lock);
    }
    task_unlock(task);
    if(!allowed){kfree_type(struct rd_vfork_link,r);return NULL;}
    return r;
}
/* Called only in task_create_internal's inherit-memory branch, before the new
 * task becomes visible or acquires threads. No COW map is created. */
static vm_map_t rd_linux_vfork_map(task_t owner,task_t borrower)
{
    vm_map_t map=VM_MAP_NULL;lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next){
        if(r->owner==owner&&r->parent==current_thread()&&!r->parent_done&&!r->borrower){
            map=r->map;vm_map_reference(map);r->borrower=borrower;break;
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
/* A pending fork or an attached borrower counts as a live user. If the
 * owner halted, the final user hands the old map to native teardown. */
static vm_map_t rd_vfork_finish_locked(struct rd_vfork_link *r)
{
    if(r->done)return VM_MAP_NULL;
    r->done=true;
    thread_wakeup((event_t)&r->done);
    if(!r->owner_terminated)return VM_MAP_NULL;
    for(struct rd_vfork_link *other=rd_vfork_links;other;other=other->next)
        if(other->owner==r->owner&&other->map==r->map&&!other->done)return VM_MAP_NULL;
    vm_map_reference(r->map);
    return r->map;
}
static void rd_vfork_terminate_deferred(vm_map_t map)
{
    if(map){
        vm_map_terminate(map);
        vm_map_deallocate(map);
    }
}
void rd_linux_vfork_end(void *token,bool failed)
{
    struct rd_vfork_link *r=token;lck_mtx_lock(&rd_vfork_lock);
    vm_map_t terminate=failed&&!r->borrower?rd_vfork_finish_locked(r):VM_MAP_NULL;
    thread_t self=current_thread();
    while(!r->done&&thread_is_active(self)&&!thread_should_abort(self)){
        /* Let a native fatal signal or sibling exec reach the return AST.
         * An ordinary signal's safe abort only causes another wait. */
        wait_result_t wait=assert_wait((event_t)&r->done,THREAD_ABORTSAFE);
        lck_mtx_unlock(&rd_vfork_lock);
        if(wait==THREAD_WAITING)thread_block(THREAD_CONTINUE_NULL);
        lck_mtx_lock(&rd_vfork_lock);
    }
    r->parent_done=true;bool dispose=rd_vfork_unlink_locked(r);
    lck_mtx_unlock(&rd_vfork_lock);
    rd_vfork_terminate_deferred(terminate);
    if(dispose)rd_vfork_dispose(r);
}
/* Both task halt on committed exec and task termination detach the borrower.
 * Owner termination is deferred while any child can still access the map. */
static bool rd_linux_vfork_terminate_map(task_t task)
{
    bool handled=false;vm_map_t terminate=VM_MAP_NULL;
    lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next){
        if(r->borrower==task&&r->map==task->map){
            handled=true;terminate=rd_vfork_finish_locked(r);break;
        }
    }
    if(!handled){
        for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next)
            if(r->owner==task&&r->map==task->map&&!r->done){r->owner_terminated=true;handled=true;}
    }
    lck_mtx_unlock(&rd_vfork_lock);
    rd_vfork_terminate_deferred(terminate);
    return handled;
}
/* The borrower keeps its map reference through final native teardown. Its
 * weak registry key is removed before the task allocation can be recycled. */
static void rd_linux_vfork_task_free(task_t task)
{
    struct rd_vfork_link *dispose=NULL;lck_mtx_lock(&rd_vfork_lock);
    for(struct rd_vfork_link *r=rd_vfork_links;r;r=r->next){
        if(r->borrower==task){
            assert(r->done);r->borrower=TASK_NULL;
            if(rd_vfork_unlink_locked(r))dispose=r;break;
        }
    }
    lck_mtx_unlock(&rd_vfork_lock);if(dispose)rd_vfork_dispose(dispose);
}
