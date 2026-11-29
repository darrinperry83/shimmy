/* Applied to BSD rtsock.c. Installed routes remain scoped to the assigned ifnet. */
int rd_linux_if_ipv4_route(struct ifnet *, uint64_t, uint32_t, uint32_t,
    uint32_t, uint32_t, uint32_t, uint32_t);

int
rd_linux_if_ipv4_route(struct ifnet *ifp, uint64_t generation, uint32_t index,
    uint32_t destination, uint32_t mask, uint32_t gateway, uint32_t preferred,
    uint32_t operation)
{
    if (!ifnet_get_ioref(ifp)) {
        return ENODEV;
    }
    int error = 0;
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
        .sin_addr.s_addr = preferred};
    struct sockaddr_dl link = {.sdl_len = sizeof(link), .sdl_family = AF_LINK,
        .sdl_index = (uint16_t)index, .sdl_type = ifnet_type(ifp)};
    struct sockaddr *net = mask == UINT32_MAX ? NULL : (struct sockaddr *)&netmask;
    struct sockaddr *gate = gateway != 0 ? (struct sockaddr *)&inet_gateway : (struct sockaddr *)&link;
    struct sockaddr *ifa = preferred != 0 ? (struct sockaddr *)&source : NULL;
    int flags = RTF_STATIC | RTF_IFSCOPE | (net == NULL ? RTF_HOST : 0) |
        (gateway != 0 ? RTF_GATEWAY : 0);

    lck_mtx_lock(rnh_lock);
    struct rtentry *existing = rt_lookup(TRUE, (struct sockaddr *)&dst, net,
        rt_tables[AF_INET], index);
    if (existing != NULL) {
        RT_LOCK(existing);
        bool scoped = existing->rt_ifp == ifp && (existing->rt_flags & RTF_IFSCOPE);
        bool managed = (existing->rt_flags & RTF_STATIC) &&
            !(existing->rt_flags & (RTF_LOCAL | RTF_BROADCAST | RTF_WASCLONED)) &&
            (!(existing->rt_flags & RTF_LLINFO) ||
            (existing->rt_gateway->sa_family == AF_LINK &&
            SDL(existing->rt_gateway)->sdl_alen == 0));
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
                error = rt_setgate(existing, rt_key(existing), gate);
                if (!error) {
                    rt_setif(existing, (struct sockaddr *)&link, ifa, gate, index);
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
    ifnet_decr_iorefcnt(ifp);
    return error;
}
