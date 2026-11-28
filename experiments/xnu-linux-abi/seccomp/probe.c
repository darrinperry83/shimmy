#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/personality.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s: %s\n", #c, strerror(errno)); return 1; } } while (0)

static void *thread_probe(void *arg)
{
    return syscall(SYS_getppid) == -1 && errno == EACCES ? arg : NULL;
}

static int kill_contract(void)
{
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        struct sock_filter instructions[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        };
        struct sock_fprog program = {.len = 4, .filter = instructions};
        if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program)) _exit(4);
        syscall(SYS_getppid);
        _exit(5);
    }
    siginfo_t info = {};
    CHECK(waitid(P_PID, (id_t)child, &info, WEXITED) == 0);
    CHECK(info.si_pid == child && (info.si_code == CLD_KILLED || info.si_code == CLD_DUMPED));
    CHECK(info.si_status == SIGSYS);
    return 0;
}

static int log_contract(void)
{
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        struct sock_filter instructions[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getpid, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_LOG),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        };
        struct sock_fprog program = {.len = 6, .filter = instructions};
        if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_LOG, &program)) _exit(6);
        if (syscall(SYS_getpid) <= 0) _exit(7);
        /* Separate the audited events within the VM kernel's rate limit. */
        if (usleep(150000)) _exit(8);
        _exit(syscall(SYS_getppid) == -1 && errno == EACCES ? 0 : 9);
    }
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        CHECK(syscall(SYS_getpid) > 0);
        CHECK(syscall(SYS_getppid) == -1 && errno == EACCES);
        return 0;
    }
    CHECK(syscall(SYS_personality, UINT32_MAX) == PER_LINUX);
    CHECK(syscall(SYS_personality, PER_LINUX) == PER_LINUX);
    CHECK(syscall(SYS_personality, UINT32_MAX) == PER_LINUX);
    CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_STRICT, 1, NULL) == -1 && errno == EINVAL);
    CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, NULL) == -1 && errno == EFAULT);
    CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_LOG, NULL) == -1 && errno == EFAULT);
    unsigned action = SECCOMP_RET_LOG;
    CHECK(syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &action) == 0);
    CHECK(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0);
    CHECK(kill_contract() == 0);
    CHECK(usleep(150000) == 0);
    CHECK(log_contract() == 0);
    struct sock_filter bad_jump[] = {
        BPF_STMT(BPF_JMP | BPF_JA, UINT32_MAX),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog bad = {.len = 2, .filter = bad_jump};
    CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &bad) == -1 && errno == EINVAL);
    struct sock_filter instructions[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_AARCH64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = {.len = sizeof(instructions) / sizeof(instructions[0]), .filter = instructions};
    CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program) == 0);
    CHECK(prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == SECCOMP_MODE_FILTER);
    CHECK(syscall(SYS_getppid) == -1 && errno == EACCES);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        if (syscall(SYS_getppid) != -1 || errno != EACCES) _exit(2);
        execl(argv[0], argv[0], "check-exec", (char *)NULL);
        _exit(3);
    }
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    int token;
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, thread_probe, &token) == 0);
    void *joined = NULL;
    CHECK(pthread_join(thread, &joined) == 0 && joined == &token);

    struct sock_filter second[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getpid, 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]) + 4),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x12345678, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EXDEV),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog next = {.len = 6, .filter = second};
    CHECK(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &next, 0, 0) == 0);
    CHECK(syscall(SYS_getpid, UINT64_C(0x1234567800000000)) == -1 && errno == EXDEV);
    CHECK(syscall(SYS_getpid, 0) > 0);
    CHECK(syscall(SYS_getppid) == -1 && errno == EACCES);
    puts("LINUX_SECCOMP_FILTER_FORK_EXEC_PASS");
    return 0;
}
