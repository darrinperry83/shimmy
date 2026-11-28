/* Revalidate queued native notes before reporting Linux epoll readability.
 * kq_count alone can include a level note whose underlying source was drained.
 * A speculative scan must retain EV_CLEAR deliveries, without acknowledging a
 * mount generation or applying Linux one-shot until actual userspace delivery.
 * Each recursive scan has its own context; native f_process may recurse down
 * the validated acyclic epoll graph while its parent queue is unlocked. */
static unsigned rd_ep_refresh(struct fileproc *fp)
{
    struct rd_epoll *e=fp_get_data(fp);unsigned count=0;
    if(e->owner!=current_proc())return 0;
    lck_mtx_lock(&e->operation);
    if(!e->queue)goto out;
    struct rd_ep_scan scan={.slots=e->snapshot,.ready=e->ready,.capacity=e->capacity,.generations=e->generations};
    if(scan.capacity){
        memset(scan.ready,0,scan.capacity*sizeof(*scan.ready));
        memset(scan.generations,0,scan.capacity*sizeof(*scan.generations));
        lck_spin_lock(&rd_ep_registry_lock);
        memcpy(scan.slots,e->slots,scan.capacity*sizeof(*scan.slots));
        lck_spin_unlock(&rd_ep_registry_lock);
        for(unsigned i=0;i<scan.capacity;i++)if(scan.slots[i].used&&scan.slots[i].armed&&scan.slots[i].pending){
            scan.ready[i]=scan.slots[i].pending;scan.generations[i]=scan.slots[i].pending_generation;
        }
    }
    struct kevent_ctx_s context={.kec_process_flags=KEVENT_FLAG_POLL|KEVENT_FLAG_IMMEDIATE,.kec_poll_fds=(void *)&scan};
    (void)kqueue_scan(e->queue,context.kec_process_flags,&context,rd_ep_callback);
    lck_spin_lock(&rd_ep_registry_lock);
    for(unsigned i=0;i<scan.capacity;i++)if(scan.slots[i].used&&scan.slots[i].armed&&e->slots[i].used&&e->slots[i].generation==scan.slots[i].generation){
        if(scan.ready[i])count++;
        if(scan.slots[i].events&0x80000000U){e->slots[i].pending=scan.ready[i];e->slots[i].pending_generation=scan.generations[i];}
    }
    lck_spin_unlock(&rd_ep_registry_lock);
    rd_ep_pending_publish(e);
out:lck_mtx_unlock(&e->operation);return count;
}
