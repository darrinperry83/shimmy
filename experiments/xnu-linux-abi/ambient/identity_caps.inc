/* Capability state is part of the deduplicated immutable credential. */
#define RD_UNIX_ROOT_CAPS 0xc1U
#define RD_SETPCAP 0x100U

uint64_t rd_linux_domain_id(proc_t);
uint64_t rd_linux_domain_network_id(proc_t);

unsigned
rd_linux_cap_supported(kauth_cred_t cred)
{
    return RDXNU_CAP_NATIVE_SET |
        (cred->cr_rd_linux_caps.admin_domain ? RDXNU_CAP_SYS_ADMIN : 0) |
        (cred->cr_rd_linux_caps.network_domain ? RDXNU_CAP_NET_ADMIN : 0);
}

static struct rd_linux_cred_caps
rd_linux_caps_read(kauth_cred_t cred)
{
    struct rd_linux_cred_caps caps = cred->cr_rd_linux_caps;
    if (!caps.explicit_sets) {
        if (kauth_cred_getuid(cred) == 0) {
            caps.effective = caps.permitted = rd_linux_cap_supported(cred);
        } else if (kauth_cred_getruid(cred) == 0 || kauth_cred_getsvuid(cred) == 0) {
            caps.permitted = rd_linux_cap_supported(cred);
        }
    }
    return caps;
}

void
rd_linux_cap_status(kauth_cred_t cred, unsigned *effective, unsigned *permitted,
    unsigned *bounding, unsigned *inheritable, unsigned *ambient)
{
    struct rd_linux_cred_caps caps = rd_linux_caps_read(cred);
    *effective = caps.effective;
    *permitted = caps.permitted;
    *bounding = rd_linux_cap_supported(cred) & ~caps.denied;
    if (inheritable) *inheritable = caps.inheritable;
    if (ambient) *ambient = caps.ambient;
}

bool
rd_linux_cap_authorize(kauth_cred_t cred, unsigned bit)
{
    return (rd_linux_caps_read(cred).effective & bit) == bit;
}

bool
rd_linux_cap_admin(proc_t p)
{
    kauth_cred_t cred = kauth_cred_get();
    uint64_t domain = cred->cr_rd_linux_caps.admin_domain;
    return domain && rd_linux_cap_authorize(cred, RDXNU_CAP_SYS_ADMIN) &&
        rd_linux_domain_id(p) == domain;
}

bool
rd_linux_cap_customized(kauth_cred_t cred)
{
    const struct rd_linux_cred_caps *caps = &cred->cr_rd_linux_caps;
    return caps->denied || caps->permitted || caps->inheritable ||
        (caps->explicit_sets && (kauth_cred_getuid(cred) == 0 ||
        kauth_cred_getruid(cred) == 0 || kauth_cred_getsvuid(cred) == 0));
}

static void
rd_linux_cap_change_uid(kauth_cred_t parent, kauth_cred_t model,
    const uint32_t old[3], const uint32_t next[3])
{
    struct rd_linux_cred_caps caps = rd_linux_caps_read(parent);
    if (old[1] == 0 && next[1] != 0) {
        caps.effective = 0;
    } else if (old[1] != 0 && next[1] == 0) {
        caps.effective = caps.permitted;
    }
    if ((!old[0] || !old[1] || !old[2]) && next[0] && next[1] && next[2]) {
        caps.ambient = 0;
        if (!(posix_cred_get(model)->cr_flags & CRF_RDXNU_KEEP_CAPS)) {
            caps.permitted = 0;
        }
    }
    caps.explicit_sets = true;
    model->cr_rd_linux_caps = caps;
    if (next[0] && next[1] && next[2]) {
        posix_cred_get(model)->cr_flags &= ~(CRF_RDXNU_ID_RESTRICTED | CRF_RDXNU_NO_ROOT_OVERRIDE);
    }
}

void
rd_linux_cap_on_exec(proc_t p, bool linux, bool setid)
{
    uint64_t domain = linux ? rd_linux_domain_id(p) : 0;
    uint64_t network_domain = domain ? rd_linux_domain_network_id(p) : 0;
    kauth_cred_proc_update(p, PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent, kauth_cred_t model) {
            posix_cred_t pc = posix_cred_get(model);
            unsigned old = pc->cr_flags;
            struct rd_linux_cred_caps caps = parent->cr_rd_linux_caps;
            pc->cr_flags &= ~(CRF_RDXNU_KEEP_CAPS | CRF_RDXNU_ID_RESTRICTED | CRF_RDXNU_NO_ROOT_OVERRIDE);
            if (!linux) {
                memset(&caps, 0, sizeof(caps));
            } else {
                if (setid) caps.ambient = 0;
                /* Keep Linux administration bound to the domain that grants it.
                 * Inherited capabilities from a different domain have no authority. */
                if (caps.admin_domain != domain) {
                    caps.inheritable &= ~RDXNU_CAP_SYS_ADMIN;
                    caps.ambient &= ~RDXNU_CAP_SYS_ADMIN;
                    caps.denied &= ~RDXNU_CAP_SYS_ADMIN;
                }
                caps.admin_domain = domain;
                if (caps.network_domain != network_domain) {
                    caps.inheritable &= ~RDXNU_CAP_NET_ADMIN;
                    caps.ambient &= ~RDXNU_CAP_NET_ADMIN;
                    caps.denied &= ~RDXNU_CAP_NET_ADMIN;
                }
                caps.network_domain = network_domain;
                unsigned supported = RDXNU_CAP_NATIVE_SET |
                    (domain ? RDXNU_CAP_SYS_ADMIN : 0) |
                    (network_domain ? RDXNU_CAP_NET_ADMIN : 0);
                caps.permitted = pc->cr_uid == 0 ?
                    ((supported & ~caps.denied) | caps.inheritable) : caps.ambient;
                caps.effective = caps.permitted;
                /* Preserve the unmodified native-root credential template. */
                caps.explicit_sets = caps.denied || caps.inheritable || caps.ambient;
                if (!caps.explicit_sets) caps.permitted = caps.effective = 0;
                if (pc->cr_uid == 0 && caps.explicit_sets &&
                    (caps.effective & RD_UNIX_ROOT_CAPS) != RD_UNIX_ROOT_CAPS) {
                    pc->cr_flags |= CRF_RDXNU_NO_ROOT_OVERRIDE;
                }
            }
            model->cr_rd_linux_caps = caps;
            return old != (unsigned)pc->cr_flags ||
                memcmp(&caps, &parent->cr_rd_linux_caps, sizeof(caps)) != 0;
        });
}

int
rd_linux_cap_drop_bound(proc_t p, unsigned capability)
{
    if (capability > 40) return EINVAL;
    __block int error = 0;
    kauth_cred_proc_update(p, PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent, kauth_cred_t model) {
            unsigned bit = (unsigned)((1ULL << capability) & rd_linux_cap_supported(parent));
            error = rd_linux_cap_authorize(parent, RD_SETPCAP) ? 0 : EPERM;
            if (error || !bit || (parent->cr_rd_linux_caps.denied & bit)) return false;
            model->cr_rd_linux_caps.denied |= bit;
            return true;
        });
    return error;
}

int
rd_linux_cap_keep(proc_t p, bool keep)
{
    kauth_cred_proc_update(p, PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent, kauth_cred_t model) {
            posix_cred_t pc = posix_cred_get(model);
            unsigned old = pc->cr_flags;
            pc->cr_flags = keep ? old | CRF_RDXNU_KEEP_CAPS : old & ~CRF_RDXNU_KEEP_CAPS;
            return old != (unsigned)pc->cr_flags;
        });
    return 0;
}

static bool
rd_linux_cap_single_thread(proc_t p)
{
    proc_lock(p);
    struct uthread *first = TAILQ_FIRST(&p->p_uthlist);
    bool single = first && !TAILQ_NEXT(first, uu_list);
    proc_unlock(p);
    return single;
}

int
rd_linux_cap_restrict(proc_t p, unsigned effective, unsigned permitted, unsigned inheritable)
{
    if (!rd_linux_cap_single_thread(p)) return ENOTSUP;
    __block int error = 0;
    kauth_cred_proc_update(p, PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent, kauth_cred_t model) {
            struct rd_linux_cred_caps prior = rd_linux_caps_read(parent);
            unsigned inheritable_allowed = prior.inheritable | prior.permitted;
            if (prior.effective & RD_SETPCAP) inheritable_allowed |= rd_linux_cap_supported(parent);
            inheritable_allowed &= prior.inheritable | ~prior.denied;
            error = 0;
            if ((effective & ~permitted) || (permitted & ~prior.permitted) ||
                (inheritable & ~inheritable_allowed)) {
                error = EPERM;
                return false;
            }
            struct rd_linux_cred_caps *caps = &model->cr_rd_linux_caps;
            caps->effective = effective;
            caps->permitted = permitted;
            caps->inheritable = inheritable;
            caps->ambient &= permitted & inheritable;
            caps->explicit_sets = true;
            posix_cred_t pc = posix_cred_get(model);
            unsigned old = pc->cr_flags;
            if ((pc->cr_uid == 0 || pc->cr_ruid == 0 || pc->cr_svuid == 0) &&
                (effective & RD_UNIX_ROOT_CAPS) != RD_UNIX_ROOT_CAPS) {
                pc->cr_flags |= CRF_RDXNU_ID_RESTRICTED | CRF_RDXNU_NO_ROOT_OVERRIDE;
            }
            return old != (unsigned)pc->cr_flags ||
                memcmp(caps, &parent->cr_rd_linux_caps, sizeof(*caps)) != 0;
        });
    return error;
}

int
rd_linux_cap_ambient(proc_t p, unsigned operation, unsigned capability)
{
    unsigned bit = operation == 4 ? 0 : (unsigned)(1ULL << capability);
    if (operation == 1) {
        kauth_cred_t cred = kauth_cred_proc_ref(p);
        bool set = (cred->cr_rd_linux_caps.ambient & bit) != 0;
        kauth_cred_unref(&cred);
        return set ? 1 : 0;
    }
    if (operation == 2 && !bit) return -EPERM;
    if (!rd_linux_cap_single_thread(p)) return -ENOTSUP;
    __block int error = 0;
    kauth_cred_proc_update(p, PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent, kauth_cred_t model) {
            struct rd_linux_cred_caps caps = rd_linux_caps_read(parent);
            error = 0;
            if (operation == 2 && !(caps.permitted & caps.inheritable & bit)) {
                error = EPERM;
                return false;
            }
            unsigned old = model->cr_rd_linux_caps.ambient;
            model->cr_rd_linux_caps.ambient = operation == 2 ? old | bit :
                operation == 3 ? old & ~bit : 0;
            return old != model->cr_rd_linux_caps.ambient;
        });
    return -error;
}
