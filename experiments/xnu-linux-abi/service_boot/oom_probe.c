/* The same raw aarch64 ELF exercises the Linux and XNU proc control. */
#define _start rd_unused_mount_start
#include "../mountnotify/probe.c"
#undef _start

static const char control[] = "/proc/self/oom_score_adj";

static long open_score(int flags)
{
    return S(56, -100, control, flags, 0, 0, 0);
}

static int score_is(const char *expected, unsigned length)
{
    char result[16];
    long fd = open_score(0);
    CHECK(fd >= 0);
    CHECK(S(63, fd, result, sizeof(result), 0, 0, 0) == length);
    for (unsigned i = 0; i < length; i++) CHECK(result[i] == expected[i]);
    CHECK(S(63, fd, result, sizeof(result), 0, 0, 0) == 0);
    CHECK(S(57, fd, 0, 0, 0, 0, 0) == 0);
    return 0;
}

static int sample_band(int protected)
{
    char message[] = "OOM_NATIVE_BAND pid=0000000000 protected=0\n";
    unsigned pid = (unsigned)S(172, 0, 0, 0, 0, 0, 0);
    for (unsigned i = 0; i < 10; i++) {
        message[sizeof("OOM_NATIVE_BAND pid=")-1 + 9-i] = (char)('0' + pid % 10);
        pid /= 10;
    }
    message[sizeof(message)-3] = (char)('0' + protected);
    CHECK(S(64, 1, message, sizeof(message)-1, 0, 0, 0) == sizeof(message)-1);
    long delay[2] = {3, 0};
    CHECK(S(101, delay, 0, 0, 0, 0, 0) == 0);
    return 0;
}

static int run_oom(unsigned long *stack)
{
    if (stack[0] == 2) {
        CHECK(score_is("-900\n", 5) == 0);
        return sample_band(1);
    }
    CHECK(S(40, "proc", "/proc", "proc", 0, 0, 0) == 0);
    CHECK(score_is("0\n", 2) == 0);
    long fd = open_score(01001); /* O_WRONLY | O_TRUNC */
    CHECK(fd >= 0);
    CHECK(S(64, fd, "-900\n", 5, 0, 0, 0) == 5);
    CHECK(score_is("-900\n", 5) == 0);
    CHECK(S(64, fd, "1001", 4, 0, 0, 0) == -22);
    CHECK(S(64, fd, 1, 4, 0, 0, 0) == -14);
    CHECK(score_is("-900\n", 5) == 0);
    long child = S(220, 17, 0, 0, 0, 0, 0);
    CHECK(child >= 0);
    if (!child) {
        CHECK(score_is("-900\n", 5) == 0);
        const char *argv[] = {"/probe", "exec", 0}, *env[] = {0};
        S(221, argv[0], argv, env, 0, 0, 0);
        return 1;
    }
    int status = -1;
    CHECK(S(260, child, &status, 0, 0, 0, 0) == child && status == 0);
    CHECK(S(64, fd, "0", 1, 0, 0, 0) == 1);
    CHECK(S(57, fd, 0, 0, 0, 0, 0) == 0);
    child = S(220, 17, 0, 0, 0, 0, 0);
    CHECK(child >= 0);
    if (!child) {
        long held = open_score(2);
        CHECK(held >= 0);
        CHECK(S(159, 0, 0, 0, 0, 0, 0) == 0);
        CHECK(S(144, 65534, 0, 0, 0, 0, 0) == 0);
        CHECK(S(146, 65534, 0, 0, 0, 0, 0) == 0);
        CHECK(S(64, held, "250", 3, 0, 0, 0) == 3);
        CHECK(S(64, held, "-900", 4, 0, 0, 0) == -13);
        char result[8];
        CHECK(S(62, held, 0, 0, 0, 0, 0) == 0);
        CHECK(S(63, held, result, sizeof(result), 0, 0, 0) == 4);
        CHECK(result[0] == '2' && result[1] == '5' && result[2] == '0' && result[3] == '\n');
        CHECK(S(57, held, 0, 0, 0, 0, 0) == 0);
        return sample_band(0);
    }
    CHECK(S(260, child, &status, 0, 0, 0, 0) == child && status == 0);
    CHECK(score_is("0\n", 2) == 0);
    CHECK(S(39, "/proc", 0, 0, 0, 0, 0) == 0);
    static const char pass[] = "LINUX_OOM_POLICY_PASS\n";
    S(64, 1, pass, sizeof(pass)-1, 0, 0, 0);
    return 0;
}

__attribute__((used)) static int oom_entry(unsigned long *stack)
{
    return run_oom(stack);
}

__attribute__((naked, noreturn)) void _start(void)
{
    __asm__ volatile("mov x0, sp\n bl oom_entry\n mov x8, #93\n svc #0\n brk #0");
}
