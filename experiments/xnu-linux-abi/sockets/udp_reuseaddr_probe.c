#include <arpa/inet.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "UDP_REUSE_CHECK line %d: %s\n", __LINE__, #condition); \
        perror("udp reuse"); \
        exit(1); \
    } \
} while (0)

static int udp_socket(int family, int option)
{
    int fd = socket(family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    if (family == AF_INET6) {
        int enabled = 1;
        CHECK(setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &enabled, sizeof(enabled)) == 0);
    }
    if (option) {
        int enabled = 1;
        CHECK(setsockopt(fd, SOL_SOCKET, option, &enabled, sizeof(enabled)) == 0);
    }
    return fd;
}

static void check_bind(int family, bool wildcard, int first_option, int second_option,
    bool different_user, bool shared)
{
    struct sockaddr_storage address = {0};
    socklen_t size;
    if (family == AF_INET) {
        struct sockaddr_in *v4 = (void *)&address;
        v4->sin_family = AF_INET;
        v4->sin_addr.s_addr = htonl(wildcard ? INADDR_ANY : INADDR_LOOPBACK);
        size = sizeof(*v4);
    } else {
        struct sockaddr_in6 *v6 = (void *)&address;
        v6->sin6_family = AF_INET6;
        v6->sin6_addr = wildcard ? in6addr_any : in6addr_loopback;
        size = sizeof(*v6);
    }
    int first = udp_socket(family, first_option);
    CHECK(bind(first, (struct sockaddr *)&address, size) == 0);
    CHECK(getsockname(first, (struct sockaddr *)&address, &size) == 0);

    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        CHECK(close(first) == 0);
        if (different_user)
            CHECK(setgid(65534) == 0 && setuid(65534) == 0);
        int second = udp_socket(family, second_option);
        int result = bind(second, (struct sockaddr *)&address, size);
        CHECK(shared ? result == 0 : (result == -1 && errno == EADDRINUSE));
        CHECK(close(second) == 0);
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(close(first) == 0);
}

int main(void)
{
    const int families[] = {AF_INET, AF_INET6};
    for (size_t i = 0; i < sizeof(families) / sizeof(families[0]); i++) {
        int family = families[i];
        check_bind(family, true, SO_REUSEADDR, SO_REUSEADDR, false, true);
        check_bind(family, false, SO_REUSEADDR, SO_REUSEADDR, true, true);
        check_bind(family, true, 0, SO_REUSEADDR, false, false);
        check_bind(family, true, SO_REUSEADDR, 0, false, false);
        check_bind(family, false, SO_REUSEPORT, SO_REUSEPORT, false, true);
    }
    puts("LINUX_UDP_REUSEADDR_PASS");
    return 0;
}
