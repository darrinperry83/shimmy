/* Private epoll graph validation. The native kqueue owns all actual notes.
 * Caller holds graph mutex and registry lock; only metadata is traversed. */
static unsigned rd_ep_walk_serial;
static int rd_ep_depth(struct rd_epoll *node,struct rd_epoll *parent,struct rd_epoll *child,unsigned mark)
{
    if(node->walk_mark==mark)return node->walk_active?-1:(int)node->walk_depth;
    node->walk_mark=mark;node->walk_active=true;unsigned depth=0;
    for(unsigned i=0;i<node->capacity;i++)if(node->slots[i].used&&node->slots[i].child){
        int next=rd_ep_depth(node->slots[i].child,parent,child,mark);
        if(next<0||next>=5)return -1;depth=MAX(depth,(unsigned)next+1);
    }
    if(node==parent){int next=rd_ep_depth(child,parent,child,mark);if(next<0||next>=5)return -1;depth=MAX(depth,(unsigned)next+1);}
    node->walk_depth=depth;node->walk_active=false;return (int)depth;
}
static int rd_ep_validate_edge(struct rd_epoll *parent,struct rd_epoll *child)
{
    int error=0;lck_spin_lock(&rd_ep_registry_lock);
    unsigned mark=++rd_ep_walk_serial;
    if(!mark){for(struct rd_epoll *e=rd_ep_registry;e;e=e->next)e->walk_mark=0;mark=++rd_ep_walk_serial;}
    for(struct rd_epoll *e=rd_ep_registry;e;e=e->next)if(e->owner==parent->owner&&rd_ep_depth(e,parent,child,mark)<0){error=ELOOP;break;}
    lck_spin_unlock(&rd_ep_registry_lock);return error;
}
static struct kqueue *rd_kqueue_from_fp(struct fileproc *fp)
{
    if(FILEGLOB_DTYPE(fp->fp_glob)==DTYPE_RDXNU_EPOLL){struct rd_epoll *e=fp_get_data(fp);return e->queue;}
    return fp_get_data(fp);
}

static unsigned rd_kqueue_count(struct fileproc *fp)
{
    struct kqueue *q=rd_kqueue_from_fp(fp);unsigned count=q?q->kq_count:0;
    if(FILEGLOB_DTYPE(fp->fp_glob)==DTYPE_RDXNU_EPOLL){struct rd_epoll *e=fp_get_data(fp);count+=os_atomic_load(&e->pending_count,acquire);}
    return count;
}
static void rd_ep_pending_publish(struct rd_epoll *e)
{
    unsigned count=0;lck_spin_lock(&rd_ep_registry_lock);
    for(unsigned i=0;i<e->capacity;i++)if(e->slots[i].used&&e->slots[i].armed&&e->slots[i].pending)count++;
    os_atomic_store(&e->pending_count,count,release);lck_spin_unlock(&rd_ep_registry_lock);
    if(count&&e->queue){struct kqfile *q=(struct kqfile *)e->queue;kqlock(q);kqfile_wakeup(q,0,THREAD_AWAKENED);kqunlock(q);}
}
