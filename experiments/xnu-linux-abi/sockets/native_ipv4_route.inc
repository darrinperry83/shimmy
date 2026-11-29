/* Applied to BSD rtsock.c. Installed routes remain scoped to the assigned ifnet. */
int rd_linux_if_ipv4_route(struct ifnet *, uint64_t, uint32_t, uint32_t,
    uint32_t, uint32_t, const struct rd_ipv4_route_metadata *, uint32_t);
void rd_linux_rtnl_route(uint32_t, int, int, const struct sockaddr *,
    const struct sockaddr *, const struct sockaddr *, const struct rd_ipv4_route_metadata *);
int rd_linux_rtnl_route_row(void *, uint32_t, int, const struct sockaddr *,
    const struct sockaddr *, const struct sockaddr *, const struct rd_ipv4_route_metadata *);
int rd_linux_rtnl_walk_routes(int, void *);
void rd_linux_if_down_routes(struct ifnet *);

/* Protected by rnh_lock. Only Linux-configured routes allocate attributes.
 * The native delete path unlinks them before an rtentry can be reused. */
struct rd_route_attributes {
    struct rd_route_attributes *next;
    struct rtentry *route;
    struct rd_ipv4_route_metadata data;
};

static struct rd_route_attributes *rd_route_attributes[64];

void
rd_linux_if_down_routes(struct ifnet *ifp)
{
    lck_mtx_lock(rnh_lock);
    for (unsigned i = 0; i < sizeof(rd_route_attributes) / sizeof(rd_route_attributes[0]); i++) {
        struct rd_route_attributes **slot = &rd_route_attributes[i];
        while (*slot) {
            struct rtentry *route = (*slot)->route;
            RT_LOCK(route);
            int flags = route->rt_flags;
            bool matches = route->rt_ifp == ifp &&
                (flags & (RTF_UP | RTF_IFSCOPE)) == (RTF_UP | RTF_IFSCOPE);
            RT_UNLOCK(route);
            /* rnh_lock pins the radix key across deletion, as in rt_fixdelete. */
            if (matches && rtrequest_locked(RTM_DELETE, rt_key(route), NULL,
                rt_mask(route), flags, NULL) == 0) {
                /* The native delete hook removed the metadata. Deletion can
                 * walk the subtree, so resume from the current bucket head. */
                slot = &rd_route_attributes[i];
            } else {
                slot = &(*slot)->next;
            }
        }
    }
    lck_mtx_unlock(rnh_lock);
}

static struct rd_route_attributes **
rd_route_attributes_slot(struct rtentry *route)
{
    LCK_MTX_ASSERT(rnh_lock, LCK_MTX_ASSERT_OWNED);
    size_t bucket = ((uintptr_t)route >> 4) % 64;
    struct rd_route_attributes **slot = &rd_route_attributes[bucket];
    while (*slot && (*slot)->route != route) {
        slot = &(*slot)->next;
    }
    return slot;
}

static void
rd_route_attributes_update(struct rtentry *route, struct rd_route_attributes **spare)
{
    RT_LOCK_ASSERT_HELD(route);
    /* Keep the host route in the radix tree, but let its ARP entry probe and
     * age. A zero expiry denotes a permanent neighbor and suppresses probes. */
    const int arp_host = RTF_HOST | RTF_LLINFO;
    if ((route->rt_flags & (arp_host | RTF_GATEWAY | RTF_LOCAL | RTF_BROADCAST |
        RTF_MULTICAST)) == arp_host && route->rt_expire == 0) {
        rt_setexpire(route, MAX(net_uptime(), 1));
    }
    struct rd_route_attributes **slot = rd_route_attributes_slot(route);
    if (*slot) {
        (*slot)->data = (*spare)->data;
    } else {
        (*spare)->route = route;
        *slot = *spare;
        *spare = NULL;
    }
}

void
rd_linux_rtnl_route_locked(struct rtentry *route, int operation)
{
    RT_LOCK_ASSERT_HELD(route);
    struct rd_route_attributes **slot = NULL;
    struct rd_route_attributes *attributes = NULL;
    if (operation == RTM_DELETE ||
        (route->rt_flags & (RTF_STATIC | RTF_IFSCOPE)) == (RTF_STATIC | RTF_IFSCOPE)) {
        slot = rd_route_attributes_slot(route);
        attributes = *slot;
    }
    if (route->rt_ifp != NULL) {
        rd_linux_rtnl_route(route->rt_ifp->if_index, operation, route->rt_flags,
            rt_key(route), rt_mask(route), route->rt_gateway,
            attributes ? &attributes->data : NULL);
    }
    if (attributes && operation == RTM_DELETE) {
        *slot = attributes->next;
        kfree_type(struct rd_route_attributes, attributes);
    }
}

static int
rd_linux_rtnl_walk_route(struct radix_node *node, void *context)
{
    struct rtentry *route = rn_rtentry(node);
    RT_LOCK(route);
    struct rd_route_attributes *attributes = NULL;
    if ((route->rt_flags & (RTF_STATIC | RTF_IFSCOPE)) == (RTF_STATIC | RTF_IFSCOPE)) {
        attributes = *rd_route_attributes_slot(route);
    }
    int error = 0;
    if (route->rt_ifp != NULL) {
        error = rd_linux_rtnl_route_row(context, route->rt_ifp->if_index, route->rt_flags,
            rt_key(route), rt_mask(route), route->rt_gateway,
            attributes ? &attributes->data : NULL);
    }
    RT_UNLOCK(route);
    return error;
}

int
rd_linux_rtnl_walk_routes(int family, void *context)
{
    static const int families[] = {AF_INET, AF_INET6};
    int error = 0;
    lck_mtx_lock(rnh_lock);
    for (unsigned i = 0; i < sizeof(families) / sizeof(families[0]) && !error; i++) {
        int af = families[i];
        struct radix_node_head *head = rt_tables[af];
        if (head && (!family || family == af)) {
            error = head->rnh_walktree(head, rd_linux_rtnl_walk_route, context);
        }
    }
    lck_mtx_unlock(rnh_lock);
    return error;
}

int
rd_linux_if_ipv4_route(struct ifnet *ifp, uint64_t generation, uint32_t index,
    uint32_t destination, uint32_t mask, uint32_t gateway,
    const struct rd_ipv4_route_metadata *metadata, uint32_t operation)
{
    if (!ifnet_get_ioref(ifp)) {
        return ENODEV;
    }
    int error = 0;
    struct rd_route_attributes *spare = NULL;
    if (generation != ifp->if_creation_generation_id) {
        error = ENODEV;
        goto done;
    }
    if (index != ifnet_index(ifp)) {
        error = EPERM;
        goto done;
    }
    struct sockaddr_in dst = {.sin_len = sizeof(dst), .sin_family = AF_INET,
        .sin_addr.s_addr = destination};
    struct sockaddr_in netmask = {.sin_len = sizeof(netmask), .sin_family = AF_INET,
        .sin_addr.s_addr = mask};
    struct sockaddr_in inet_gateway = {.sin_len = sizeof(inet_gateway), .sin_family = AF_INET,
        .sin_addr.s_addr = gateway};
    struct sockaddr_in source = {.sin_len = sizeof(source), .sin_family = AF_INET,
        .sin_addr.s_addr = metadata->preferred};
    struct sockaddr_dl link = {.sdl_len = sizeof(link), .sdl_family = AF_LINK,
        .sdl_index = (uint16_t)index, .sdl_type = ifnet_type(ifp)};
    struct sockaddr *net = mask == UINT32_MAX ? NULL : (struct sockaddr *)&netmask;
    struct sockaddr *gate = gateway != 0 ? (struct sockaddr *)&inet_gateway : (struct sockaddr *)&link;
    struct sockaddr *ifa = metadata->preferred != 0 ? (struct sockaddr *)&source : NULL;
    int flags = RTF_STATIC | RTF_IFSCOPE | (net == NULL ? RTF_HOST : 0) |
        (gateway != 0 ? RTF_GATEWAY : 0);

    if (operation != 0) {
        spare = kalloc_type(struct rd_route_attributes, Z_WAITOK | Z_ZERO);
        if (!spare) {
            error = ENOMEM;
            goto done;
        }
        spare->data = *metadata;
    }
    lck_mtx_lock(rnh_lock);
    if (operation != 0 && !(ifnet_flags(ifp) & IFF_UP)) {
        error = ENETDOWN;
        goto unlock;
    }
    struct rtentry *existing = rt_lookup(TRUE, (struct sockaddr *)&dst, net,
        rt_tables[AF_INET], index);
    if (existing != NULL) {
        RT_LOCK(existing);
        bool scoped = existing->rt_ifp == ifp && (existing->rt_flags & RTF_IFSCOPE);
        bool owned = scoped && *rd_route_attributes_slot(existing) != NULL;
        bool managed = (existing->rt_flags & RTF_STATIC) &&
            !(existing->rt_flags & (RTF_LOCAL | RTF_BROADCAST | RTF_WASCLONED)) &&
            (owned || !(existing->rt_flags & RTF_LLINFO));
        if (!scoped) {
            RT_UNLOCK(existing);
            rtfree_locked(existing);
            existing = NULL;
        } else if (!managed) {
            error = operation == 0 ? EPERM : EEXIST;
        } else if (operation == 1) {
            error = EEXIST;
        } else if (operation == 0 && gateway != 0 &&
            (existing->rt_gateway->sa_family != AF_INET ||
            SIN(existing->rt_gateway)->sin_addr.s_addr != gateway)) {
            error = ESRCH;
        } else if (operation != 0) {
            if ((existing->rt_flags & RTF_GATEWAY) != (flags & RTF_GATEWAY)) {
                error = EOPNOTSUPP;
            } else {
                bool preserve_neighbor = owned && gateway == 0 &&
                    existing->rt_gateway->sa_family == AF_LINK;
                if (!preserve_neighbor) {
                    error = rt_setgate(existing, rt_key(existing), gate);
                }
                if (!error) {
                    rt_setif(existing, (struct sockaddr *)&link, ifa,
                        preserve_neighbor ? existing->rt_gateway : gate, index);
                    rd_route_attributes_update(existing, &spare);
                    rd_linux_rtnl_route_locked(existing, RTM_CHANGE);
                }
            }
        }
        if (existing != NULL) {
            RT_UNLOCK(existing);
            rtfree_locked(existing);
            if (!error && operation == 0) {
                error = rtrequest_scoped_locked(RTM_DELETE, (struct sockaddr *)&dst, gate,
                    net, flags, NULL, index);
            }
            goto unlock;
        }
    }
    if (operation == 0 || operation == 2) {
        error = ESRCH;
        goto unlock;
    }
    struct rtentry *route = NULL;
    error = rd_route_socket_add_locked((struct sockaddr *)&dst, gate, net, flags, &route, index);
    if (!error && route != NULL) {
        RT_LOCK(route);
        rt_setif(route, (struct sockaddr *)&link, ifa, gate, index);
        bool matches = route->rt_ifp == ifp;
        if (matches) {
            rd_route_attributes_update(route, &spare);
            rd_linux_rtnl_route_locked(route, RTM_ADD);
        }
        RT_REMREF_LOCKED(route);
        RT_UNLOCK(route);
        if (!matches) {
            (void)rtrequest_scoped_locked(RTM_DELETE, (struct sockaddr *)&dst, gate,
                net, flags, NULL, index);
            error = ENETUNREACH;
        }
    }
unlock:
    lck_mtx_unlock(rnh_lock);
done:
    if (spare) {
        kfree_type(struct rd_route_attributes, spare);
    }
    ifnet_decr_iorefcnt(ifp);
    return error;
}
