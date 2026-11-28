#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s: %s\n", #x, strerror(errno)); return 1; } } while (0)

static const unsigned admin = 1U << CAP_SYS_ADMIN;
static const unsigned expected = (1U << CAP_SETPCAP) | (1U << CAP_NET_BIND_SERVICE) | (1U << CAP_NET_RAW);
static struct __user_cap_header_struct header = {_LINUX_CAPABILITY_VERSION_3, 0};
static struct __user_cap_data_struct data[2];

static int network_authority(int allowed)
{
    int fd = socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_ICMP);
    if (allowed) { CHECK(fd >= 0 && close(fd) == 0); }
    else { CHECK(fd < 0 && errno == EPERM); }
    fd = socket(AF_INET6, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_ICMPV6);
    if (allowed) { CHECK(fd >= 0 && close(fd) == 0); }
    else { CHECK(fd < 0 && errno == EPERM); }

    fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    CHECK(fd >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(899),
        .sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)}};
    int result = bind(fd, (struct sockaddr *)&address, sizeof(address));
    if (allowed) { CHECK(result == 0); }
    else { CHECK(result < 0 && errno == EACCES); }
    CHECK(close(fd) == 0);
    return 0;
}

int main(int argc, char **argv)
{
    const unsigned caps[] = {CAP_SETPCAP, CAP_NET_BIND_SERVICE, CAP_NET_RAW};
    CHECK(syscall(SYS_capget, &header, data) == 0);
    if (argc == 2 && strcmp(argv[1], "check-dropped") == 0) {
        CHECK(getuid() == 65534 && data[0].effective == 0 && data[0].permitted == 0);
        for (unsigned i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
            CHECK(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_IS_SET, caps[i], 0, 0) == 0);
            CHECK(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, caps[i], 0, 0) == -1 && errno == EPERM);
        }
        CHECK(network_authority(0) == 0);
        puts("SYSTEMD_RESOLVED_CAPS_EXEC_PASS");
        return 0;
    }
    if (argc == 2) {
        CHECK(getuid() == 65534 && geteuid() == 65534);
        CHECK(data[0].effective == expected && data[0].permitted == expected && data[0].inheritable == expected);
        CHECK(data[1].effective == 0 && data[1].permitted == 0 && data[1].inheritable == 0);
        for (unsigned i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
            CHECK(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_IS_SET, caps[i], 0, 0) == 1);
        }
        CHECK(network_authority(1) == 0);
        CHECK(prctl(PR_CAPBSET_READ, CAP_SYS_ADMIN, 0, 0, 0) == 0);
        struct sock_filter allow[] = { BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW) };
        struct sock_fprog program = {.len = 1, .filter = allow};
        CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) == -1 && errno == EACCES);
        memset(data, 0, sizeof(data));
        CHECK(syscall(SYS_capset, &header, data) == 0);
        CHECK(network_authority(0) == 0);
        execl(argv[0], argv[0], "check-dropped", (char *)NULL);
        perror("exec after capability drop");
        return 1;
    }
    CHECK((data[0].permitted & (expected | admin)) == (expected | admin));
    CHECK(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, CAP_NET_BIND_SERVICE, 0, 0) == -1 && errno == EPERM);
    CHECK(prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0) == 0);
    data[0].inheritable = expected;
    CHECK(syscall(SYS_capset, &header, data) == 0);
    CHECK(setgroups(0, NULL) == 0 && setresgid(65534, 65534, 65534) == 0);
    CHECK(prctl(PR_SET_SECUREBITS, 0, 0, 0, 0) == 0);
    CHECK(prctl(PR_SET_SECUREBITS, 16, 0, 0, 0) == 0);
    CHECK(prctl(PR_GET_SECUREBITS, 0, 0, 0, 0) == 16);
    CHECK(setresuid(65534, 65534, 65534) == 0);
    memset(data, 0, sizeof(data));
    data[0] = (struct __user_cap_data_struct){expected | admin, expected | admin, expected | admin};
    CHECK(syscall(SYS_capset, &header, data) == 0);
    CHECK(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 0);
    struct sock_filter allow[] = { BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW) };
    struct sock_fprog program = {.len = 1, .filter = allow};
    CHECK(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) == 0);
    CHECK(prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == SECCOMP_MODE_FILTER);
    CHECK(prctl(PR_CAPBSET_DROP, CAP_SYS_ADMIN, 0, 0, 0) == 0);
    data[0] = (struct __user_cap_data_struct){expected, expected, expected};
    CHECK(syscall(SYS_capset, &header, data) == 0);
    for (unsigned i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        CHECK(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, caps[i], 0, 0) == 0);
    }
    execl(argv[0], argv[0], "check-exec", (char *)NULL);
    perror("exec");
    return 1;
}
