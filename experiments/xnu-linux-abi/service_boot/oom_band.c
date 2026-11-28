/* Read a live process's actual effective band from the Darwin kernel. */
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>

extern int memorystatus_control(uint32_t, int32_t, uint32_t, void *, size_t);
enum { MEMORYSTATUS_CMD_GET_PRIORITY_LIST = 1 };
struct native_priority_entry {
    pid_t pid;
    int32_t priority;
    uint64_t user_data;
    int32_t limit;
    uint32_t state;
};

int
main(int argc, char **argv)
{
    if (argc != 2) return 2;
    char *end;
    errno = 0;
    long pid = strtol(argv[1], &end, 10);
    if (errno || *end || pid <= 0 || pid > INT_MAX) return 2;
    struct native_priority_entry entry = {};
    int bytes = memorystatus_control(MEMORYSTATUS_CMD_GET_PRIORITY_LIST,
        (pid_t)pid, 0, &entry, sizeof(entry));
    if (bytes != sizeof(entry) || entry.pid != pid) {
        perror("memorystatus_control");
        return 1;
    }
    printf("%d\n", entry.priority);
    return 0;
}
