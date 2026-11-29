/* Applied to BSD if.c. The route socket has already checked domain authority. */
int rd_linux_if_ipv4_address(struct ifnet *, uint64_t, uint32_t,
    uint32_t, uint32_t, uint32_t, uint32_t);

static LCK_GRP_DECLARE(rd_ipv4_address_group, "rd_ipv4_address");
static LCK_MTX_DECLARE(rd_ipv4_address_lock, &rd_ipv4_address_group);

int
rd_linux_if_ipv4_address(struct ifnet *ifp, uint64_t generation, uint32_t index,
    uint32_t local, uint32_t mask, uint32_t broadcast, uint32_t operation)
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
    struct sockaddr_in address = {.sin_len = sizeof(address), .sin_family = AF_INET,
        .sin_addr.s_addr = local};
    if (operation == 0) {
        struct ifreq request = {};
        strlcpy(request.ifr_name, ifp->if_xname, sizeof(request.ifr_name));
        memcpy(&request.ifr_addr, &address, sizeof(address));
        lck_mtx_lock(&rd_ipv4_address_lock);
        error = in_control(NULL, SIOCDIFADDR, (caddr_t)&request, ifp, kernproc);
        lck_mtx_unlock(&rd_ipv4_address_lock);
        goto done;
    }
    struct in_aliasreq request = {};
    strlcpy(request.ifra_name, ifp->if_xname, sizeof(request.ifra_name));
    request.ifra_addr = address;
    request.ifra_mask = (struct sockaddr_in){.sin_len = sizeof(address), .sin_family = AF_INET,
        .sin_addr.s_addr = mask};
    if (broadcast != 0) {
        request.ifra_broadaddr = (struct sockaddr_in){.sin_len = sizeof(address),
            .sin_family = AF_INET, .sin_addr.s_addr = broadcast};
    }
    lck_mtx_lock(&rd_ipv4_address_lock);
    struct ifaddr *current = ifa_ifwithaddr_scoped((struct sockaddr *)&address, index);
    bool exists = current != NULL && current->ifa_ifp == ifp;
    if (current != NULL) {
        ifa_remref(current);
    }
    if (exists && operation == 1) {
        error = EEXIST;
    } else {
        error = in_control(NULL, SIOCAIFADDR, (caddr_t)&request, ifp, kernproc);
    }
    lck_mtx_unlock(&rd_ipv4_address_lock);
done:
    ifnet_decr_iorefcnt(ifp);
    return error;
}
