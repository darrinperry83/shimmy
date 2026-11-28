#ifndef RDXNU_LANDLOCK_POLICY_H
#define RDXNU_LANDLOCK_POLICY_H

enum {
    RD_LL_EXECUTE     = 1U << 0,
    RD_LL_WRITE_FILE  = 1U << 1,
    RD_LL_READ_FILE   = 1U << 2,
    RD_LL_READ_DIR    = 1U << 3,
    RD_LL_REMOVE_DIR  = 1U << 4,
    RD_LL_REMOVE_FILE = 1U << 5,
    RD_LL_MAKE_CHAR   = 1U << 6,
    RD_LL_MAKE_DIR    = 1U << 7,
    RD_LL_MAKE_REG    = 1U << 8,
    RD_LL_MAKE_SOCK   = 1U << 9,
    RD_LL_MAKE_FIFO   = 1U << 10,
    RD_LL_MAKE_BLOCK  = 1U << 11,
    RD_LL_MAKE_SYM    = 1U << 12,
    RD_LL_ABI1_MASK   = (1U << 13) - 1,
    RD_LL_FILE_MASK   = RD_LL_EXECUTE | RD_LL_WRITE_FILE | RD_LL_READ_FILE,
};

#ifdef KERNEL
/* A file lookup must supply the resolved parent from that lookup. A vnode
 * alone is insufficient for an object that has more than one name. */
bool rd_landlock_active(void);
int rd_landlock_check(vnode_t, vnode_t, uint32_t, vfs_context_t);
int rd_landlock_lookup_exec(const char *, vnode_t *, vfs_context_t);
uint32_t rd_landlock_create_right(enum vtype);
uint32_t rd_landlock_remove_right(enum vtype);
void rd_landlock_inherit(struct uthread *, struct uthread *);
void rd_landlock_cleanup(struct uthread *);
int rd_landlock_call(proc_t, unsigned, uint64_t, uint64_t, uint64_t, uint64_t, int32_t *);
#endif
#endif
