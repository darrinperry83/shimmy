/* Shared Linux/XNU test for descriptor-based metadata and sticky exec policy. */
#define _start rd_unused_mount_start
#include "../mountnotify/probe.c"
#undef _start

enum {
    AT_CURRENT_DIR = -100,
    AT_EMPTY = 0x1000,
    OPEN_PATH = 0x200000,
    OPEN_NOATIME = 0x40000,
    OPEN_DIRECTORY = 0x4000,
    PR_SET_NO_NEW_PRIVS = 38,
    PR_GET_NO_NEW_PRIVS = 39,
    PR_SET_MDWE = 65,
    PR_GET_MDWE = 66,
    LIMIT_REALTIME_PRIORITY = 14,
};

struct metadata {
    unsigned mask, block_size;
    U attributes;
    unsigned links, uid, gid;
    unsigned short mode, pad;
    U inode, size, blocks, attributes_mask;
    struct { long seconds; unsigned nanoseconds, pad; } atime;
    unsigned char rest[176];
};
_Static_assert(sizeof(struct metadata) == 256, "Linux statx buffer size");

static void policy_trace_value(const char *label, unsigned length, U value)
{
    static const char digits[] = "0123456789abcdef";
    char text[] = "0x0000000000000000\n";
    for (unsigned i = 0; i < 16; i++) text[17-i] = digits[(value >> (4*i)) & 15];
    S(64, 1, label, length, 0, 0, 0);
    S(64, 1, text, sizeof(text)-1, 0, 0, 0);
}
#define TRACE(label,value) policy_trace_value(label " ", sizeof(label), (U)(value))

static int check_realtime_limit(void)
{
    U limit[2] = {1, 1};
    CHECK(S(163, LIMIT_REALTIME_PRIORITY, limit, 0, 0, 0, 0) == 0);
    CHECK(limit[0] == 0 && limit[1] == 0);
    return 0;
}

static long uid_from_nonzero_svc(void)
{
    register U uid __asm__("x0");
    register U linux_number __asm__("x8") = 174; /* getuid */
    register U darwin_number __asm__("x16") = 20; /* Darwin getpid */
    __asm__ volatile("svc #0x80" : "=r"(uid) : "r"(linux_number), "r"(darwin_number) : "memory", "cc");
    return (long)uid;
}

static volatile int delivered_signal;

static void record_signal(int number)
{
    delivered_signal = number;
}

static int check_mdwe_memory(int enabled)
{
    enum { page = 16384, read = 1, write = 2, exec = 4, private_anon = 0x22 };
    long mapping = S(222, 0, 2 * page, read | exec, private_anon, -1, 0);
    CHECK(mapping > 0);
    CHECK(S(226, mapping, page, read | exec, 0, 0, 0) == 0);
    CHECK(S(226, mapping + page, page, read, 0, 0, 0) == 0);
    CHECK(S(226, mapping, 2 * page, read | exec, 0, 0, 0) == (enabled ? -13 : 0));
    if (enabled) {
        CHECK(S(226, mapping, page, read | write | exec, 0, 0, 0) == -13);
        CHECK(S(222, 0, page, read | write | exec, private_anon, -1, 0) == -13);
    }
    CHECK(S(215, mapping, 2 * page, 0, 0, 0, 0) == 0);
    mapping = S(222, 0, page, read | write, private_anon, -1, 0);
    CHECK(mapping > 0);
    CHECK(S(226, mapping, page, read | exec, 0, 0, 0) == (enabled ? -13 : 0));
    CHECK(S(215, mapping, page, 0, 0, 0, 0) == 0);
    return 0;
}

static int wait_pass(long child)
{
    int status = -1;
    CHECK(S(260, child, &status, 0, 0, 0, 0) == child);
    CHECK(status == 0);
    return 0;
}

static int check_mdwe(unsigned flags)
{
    long child = S(220, 17, 0, 0, 0, 0, 0);
    CHECK(child >= 0);
    if (child) return wait_pass(child);

    CHECK(S(167, PR_GET_MDWE, 0, 0, 0, 0, 0) == 0);
    CHECK(S(167, PR_GET_MDWE, 0, 1, 0, 0, 0) == -22);
    CHECK(S(167, PR_SET_MDWE, 2, 0, 0, 0, 0) == -22);
    CHECK(S(167, PR_SET_MDWE, flags, 0, 0, 0, 0) == 0);
    CHECK(S(167, PR_SET_MDWE, flags, 0, 0, 0, 0) == 0);
    CHECK(S(167, PR_SET_MDWE, 0, 0, 0, 0, 0) == -1);
    CHECK(S(167, PR_GET_MDWE, 0, 0, 0, 0, 0) == flags);
    CHECK(check_mdwe_memory(1) == 0);

    const struct { void (*handler)(int); U flags, restorer, mask; } action = {record_signal, 0, 0, 0};
    CHECK(S(134, 10, &action, 0, 8, 0, 0) == 0); /* rt_sigaction(SIGUSR1) */
    CHECK(S(129, S(172, 0, 0, 0, 0, 0, 0), 10, 0, 0, 0, 0) == 0);
    CHECK(delivered_signal == 10);

    unsigned inherited = flags == 1;
    long grandchild = S(220, 17, 0, 0, 0, 0, 0);
    if (!grandchild) {
        int result = S(167, PR_GET_MDWE, 0, 0, 0, 0, 0) == inherited &&
                     check_mdwe_memory(inherited) == 0 ? 0 : 206;
        S(93, result, 0, 0, 0, 0, 0);
        __builtin_unreachable();
    }
    CHECK(grandchild > 0 && wait_pass(grandchild) == 0);
    const char *args[] = {"/probe", "mdwe", inherited ? "1" : "0", 0}, *env[] = {0};
    TRACE("MDWE_EXEC_ERROR", S(221, args[0], args, env, 0, 0, 0));
    CHECK(0 && "exec with MDWE");
    return 205;
}

static int run(void *entry)
{
    U *stack = entry;
    if (stack[0] == 3) {
        int inherited = *(const char *)stack[3] == '1';
        CHECK(S(167, PR_GET_MDWE, 0, 0, 0, 0, 0) == inherited);
        return check_mdwe_memory(inherited);
    }
    if (stack[0] == 2) {
        TRACE("EXEC_POLICY_REEXEC_NNP", S(167, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0, 0));
        TRACE("EXEC_POLICY_REEXEC_UID", S(175, 0, 0, 0, 0, 0, 0));
        CHECK(S(167, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0, 0) == 1);
        CHECK(S(175, 0, 0, 0, 0, 0, 0) == 65534); /* effective UID */
        CHECK(S(177, 0, 0, 0, 0, 0, 0) == 65534); /* effective GID */
        CHECK(check_realtime_limit() == 0);
        return 0;
    }
    CHECK(S(167, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0, 0) == 0);
    CHECK(S(167, PR_GET_NO_NEW_PRIVS, 1, 0, 0, 0, 0) == -22);
    CHECK(S(167, PR_SET_NO_NEW_PRIVS, 1, 1, 0, 0, 0) == -22);
    CHECK(uid_from_nonzero_svc() == S(174, 0, 0, 0, 0, 0, 0));
    CHECK(check_mdwe(1) == 0);
    CHECK(check_mdwe(3) == 0);
    CHECK(S(167, PR_GET_MDWE, 0, 0, 0, 0, 0) == 0);
    const U zero[2] = {0, 0}, invalid[2] = {1, 0};
    CHECK(S(164, LIMIT_REALTIME_PRIORITY, invalid, 0, 0, 0, 0) == -22);
    CHECK(S(164, LIMIT_REALTIME_PRIORITY, 1, 0, 0, 0, 0) == -14);
    CHECK(S(164, LIMIT_REALTIME_PRIORITY, zero, 0, 0, 0, 0) == 0);
    U old[2] = {1, 1};
    CHECK(S(261, 0, LIMIT_REALTIME_PRIORITY, zero, old, 0, 0) == 0);
    CHECK(old[0] == 0 && old[1] == 0);
    CHECK(S(261, 0, LIMIT_REALTIME_PRIORITY, 0, 1, 0, 0) == -14);

    CHECK(S(34, AT_CURRENT_DIR, "/held", 0700, 0, 0, 0) == 0);
    long directory = S(56, AT_CURRENT_DIR, "/held", OPEN_PATH, 0, 0, 0);
    CHECK(directory >= 0);
    CHECK(S(38, AT_CURRENT_DIR, "/held", AT_CURRENT_DIR, "/moved", 0, 0) == 0);
    CHECK(S(54, directory, "", 65534, 65534, AT_EMPTY, 0) == 0);
    CHECK(S(452, directory, "", 0750, AT_EMPTY, 0, 0) == 0);
    struct metadata st = {};
    CHECK(S(291, AT_CURRENT_DIR, "/moved", 0, 0x7ff, &st, 0) == 0);
    CHECK((st.mode & 07777) == 0750 && st.uid == 65534 && st.gid == 65534);
    long noatime = S(56, AT_CURRENT_DIR, "/moved", OPEN_DIRECTORY | OPEN_NOATIME, 0, 0, 0);
    CHECK(noatime >= 0);
    long flags = S(25, noatime, 3, 0, 0, 0, 0);
    CHECK(flags >= 0 && (flags & OPEN_NOATIME));
    char entries[512];
    CHECK(S(61, noatime, entries, sizeof(entries), 0, 0, 0) > 0);
    CHECK(S(57, noatime, 0, 0, 0, 0, 0) == 0);
    struct metadata after = {};
    CHECK(S(291, AT_CURRENT_DIR, "/moved", 0, 0x7ff, &after, 0) == 0);
    CHECK(st.atime.seconds == after.atime.seconds &&
          st.atime.nanoseconds == after.atime.nanoseconds);

    CHECK(S(452, directory, "", 0777, 0, 0, 0) == -2);
    CHECK(S(57, directory, 0, 0, 0, 0, 0) == 0);
    CHECK(S(35, AT_CURRENT_DIR, "/moved", 0x200, 0, 0, 0) == 0);

    /* The supervisor provides a disposable chroot and a root-owned probe. */
    CHECK(S(53, AT_CURRENT_DIR, "/", 0755, 0, 0, 0) == 0);
    CHECK(S(53, AT_CURRENT_DIR, "/probe", 06755, 0, 0, 0) == 0);
    CHECK(S(167, PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0, 0) == 0);
    CHECK(S(167, PR_SET_NO_NEW_PRIVS, 0, 0, 0, 0, 0) == -22);
    long child = S(220, 17, 0, 0, 0, 0, 0);
    CHECK(child >= 0);
    if (!child) {
        CHECK(S(167, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0, 0) == 1);
        CHECK(check_realtime_limit() == 0);
        CHECK(S(159, 0, 0, 0, 0, 0, 0) == 0);
        CHECK(S(144, 65534, 0, 0, 0, 0, 0) == 0);
        CHECK(S(146, 65534, 0, 0, 0, 0, 0) == 0);
        const U raised[2] = {0, 1};
        CHECK(S(164, LIMIT_REALTIME_PRIORITY, raised, 0, 0, 0, 0) == -1);
        int priority = 1;
        CHECK(S(119, 0, 1, &priority, 0, 0, 0) < 0); /* sched_setscheduler, SCHED_FIFO */
        CHECK(S(56, AT_CURRENT_DIR, "/probe", OPEN_NOATIME, 0, 0, 0) == -1);
        const char *args[] = {"/probe", "check", 0}, *env[] = {0};
        long error = S(221, args[0], args, env, 0, 0, 0);
        TRACE("EXEC_POLICY_EXEC_ERROR", error);
        CHECK(0 && "exec set-ID test image");
    }
    int status = -1;
    long reaped = S(260, child, &status, 0, 0, 0, 0);
    if (reaped != child || status) {
        TRACE("EXEC_POLICY_WAIT_RESULT", reaped);
        TRACE("EXEC_POLICY_WAIT_STATUS", status);
    }
    CHECK(reaped == child && status == 0);
    static const char pass[] = "LINUX_EXEC_POLICY_PASS\n";
    S(64, 1, pass, sizeof(pass) - 1, 0, 0, 0);
    return 0;
}

__attribute__((used)) static int policy_entry(void *stack)
{
    return run(stack);
}

__attribute__((naked, noreturn)) void _start(void)
{
    __asm__ volatile("mov x0, sp\n bl policy_entry\n mov x8, #93\n svc #0\n brk #0");
}
