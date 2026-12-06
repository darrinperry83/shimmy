#include "input_queue.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static void key(struct rd_input_queue *queue, unsigned usage, int down)
{
    rd_input_key(queue, 7, usage, down);
}

static void mapping_and_real_pty(void)
{
    struct rd_input_queue queue;
    assert(rd_input_init(&queue) == 0);
    rd_input_key(&queue, 1, 4, 1); /* non-keyboard page ignored */
    key(&queue, 4, 0);             /* key release produces no byte */
    key(&queue, 4, 1);             /* a */
    key(&queue, 225, 1);           /* left Shift */
    key(&queue, 30, 1);            /* ! */
    key(&queue, 225, 0);
    key(&queue, 224, 1);           /* left Control */
    key(&queue, 6, 1);             /* Ctrl-C */
    key(&queue, 29, 1);            /* Ctrl-Z */
    key(&queue, 224, 0);
    key(&queue, 226, 1);           /* left Alt */
    key(&queue, 4, 1);             /* Esc-a */
    key(&queue, 226, 0);
    key(&queue, 42, 1);            /* DEL */
    key(&queue, 82, 1);            /* Up */
    const unsigned char expected[] = {'a', '!', 3, 26, 27, 'a', 127, 27, '[', 'A'};
    assert(rd_input_pending(&queue) == sizeof(expected));

    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    assert(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    const char *name = ptsname(master);
    assert(name);
    int slave = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK);
    assert(slave >= 0);
    struct termios attrs;
    assert(tcgetattr(slave, &attrs) == 0);
    cfmakeraw(&attrs);
    assert(tcsetattr(slave, TCSANOW, &attrs) == 0);
    int flags = fcntl(master, F_GETFL);
    assert(flags >= 0 && (flags & O_NONBLOCK));
    assert(fcntl(master, F_SETFL, flags & ~O_NONBLOCK) == 0);
    errno = 0;
    assert(rd_input_drain(&queue, master) == -1 && errno == EINVAL);
    assert(rd_input_pending(&queue) == sizeof(expected));
    assert(fcntl(master, F_SETFL, flags) == 0);
    assert(rd_input_drain(&queue, master) == (ssize_t)sizeof(expected));
    unsigned char actual[sizeof(expected)] = {0};
    size_t received = 0;
    while (received < sizeof(actual)) {
        struct pollfd ready = {.fd = slave, .events = POLLIN};
        assert(poll(&ready, 1, 1000) == 1);
        ssize_t count = read(slave, actual + received, sizeof(actual) - received);
        assert(count > 0);
        received += (size_t)count;
    }
    assert(memcmp(actual, expected, sizeof(expected)) == 0);
    assert(rd_input_pending(&queue) == 0);
    close(slave);
    close(master);
    rd_input_destroy(&queue);
}

static void bounded_sequences(void)
{
    struct rd_input_queue queue;
    assert(rd_input_init(&queue) == 0);
    for (unsigned i = 0; i < RD_INPUT_CAPACITY - 1; i++) key(&queue, 4, 1);
    assert(rd_input_pending(&queue) == RD_INPUT_CAPACITY - 1);
    key(&queue, 82, 1); /* three-byte arrow must be dropped whole */
    assert(rd_input_pending(&queue) == RD_INPUT_CAPACITY - 1);
    assert(queue.dropped_sequences == 1);
    key(&queue, 42, 1); /* one remaining byte fits */
    assert(rd_input_pending(&queue) == RD_INPUT_CAPACITY);
    rd_input_destroy(&queue);
}

int main(void)
{
    mapping_and_real_pty();
    bounded_sequences();
    static const char result[] = "RDXNU_PHYSICAL_INPUT_OFFLINE_PASS\n";
    (void)write(STDOUT_FILENO, result, sizeof(result) - 1);
    return 0;
}
