#define _GNU_SOURCE
#include <arpa/inet.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "MULTICAST_CHECK line %d: %s\n", __LINE__, #condition); \
        perror("multicast"); \
        exit(1); \
    } \
} while (0)

static void set_int(int fd, int level, int name, int value)
{
    CHECK(setsockopt(fd, level, name, &value, sizeof(value)) == 0);
}

static void expect_int(int fd, int level, int name, int expected)
{
    int value = -2;
    socklen_t length = sizeof(value);
    CHECK(getsockopt(fd, level, name, &value, &length) == 0);
    CHECK(length == sizeof(value) && value == expected);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    unsigned index = if_nametoindex(argv[1]);
    CHECK(index);
    int ipv4 = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int ipv6 = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    CHECK(ipv4 >= 0 && ipv6 >= 0);

    set_int(ipv4, IPPROTO_IP, IP_MULTICAST_TTL, -1);
    expect_int(ipv4, IPPROTO_IP, IP_MULTICAST_TTL, 1);
    set_int(ipv4, IPPROTO_IP, IP_MULTICAST_TTL, 255);
    expect_int(ipv4, IPPROTO_IP, IP_MULTICAST_TTL, 255);
    set_int(ipv4, IPPROTO_IP, IP_MULTICAST_LOOP, 256);
    expect_int(ipv4, IPPROTO_IP, IP_MULTICAST_LOOP, 1);
    set_int(ipv4, IPPROTO_IP, IP_MTU_DISCOVER, IP_PMTUDISC_DONT);
    expect_int(ipv4, IPPROTO_IP, IP_MTU_DISCOVER, IP_PMTUDISC_DONT);
    struct ip_mreqn ipv4_group = {.imr_ifindex = (int)index};
    CHECK(inet_pton(AF_INET, "239.255.59.17", &ipv4_group.imr_multiaddr) == 1);
    CHECK(setsockopt(ipv4, IPPROTO_IP, IP_MULTICAST_IF, &ipv4_group, sizeof(ipv4_group)) == 0);
    CHECK(setsockopt(ipv4, IPPROTO_IP, IP_ADD_MEMBERSHIP, &ipv4_group, sizeof(ipv4_group)) == 0);
    CHECK(setsockopt(ipv4, IPPROTO_IP, IP_DROP_MEMBERSHIP, &ipv4_group, sizeof(ipv4_group)) == 0);
    CHECK(close(ipv4) == 0);
    puts("LINUX_IPV4_MULTICAST_PASS");

    set_int(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, 255);
    expect_int(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, 255);
    set_int(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, 1);
    expect_int(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, 1);
    set_int(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_IF, (int)index);
    expect_int(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_IF, (int)index);
    set_int(ipv6, IPPROTO_IPV6, IPV6_V6ONLY, 1);
    expect_int(ipv6, IPPROTO_IPV6, IPV6_V6ONLY, 1);
    struct ipv6_mreq ipv6_group = {.ipv6mr_interface = index};
    CHECK(inet_pton(AF_INET6, "ff02::b117", &ipv6_group.ipv6mr_multiaddr) == 1);
    CHECK(setsockopt(ipv6, IPPROTO_IPV6, IPV6_JOIN_GROUP, &ipv6_group, sizeof(ipv6_group)) == 0);
    CHECK(setsockopt(ipv6, IPPROTO_IPV6, IPV6_LEAVE_GROUP, &ipv6_group, sizeof(ipv6_group)) == 0);
    CHECK(close(ipv6) == 0);
    puts("LINUX_IPV6_MULTICAST_PASS");
    return 0;
}
