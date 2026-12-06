#include "input_queue.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

int rd_input_init(struct rd_input_queue *queue)
{
    memset(queue, 0, sizeof(*queue));
    return pthread_mutex_init(&queue->lock, NULL);
}

void rd_input_destroy(struct rd_input_queue *queue)
{
    (void)pthread_mutex_destroy(&queue->lock);
}

void rd_input_key(struct rd_input_queue *queue, unsigned page, unsigned usage,
                  int down)
{
    if (page != 7 || usage > 255) return; /* USB keyboard/keypad page only. */
    char mapped[8];
    pthread_mutex_lock(&queue->lock);
    queue->key_events++;
    unsigned length = rd_keyboard_key(&queue->keyboard, usage, down, mapped);
    if (length > RD_INPUT_CAPACITY - queue->count) {
        queue->dropped_sequences++;
    } else {
        for (unsigned i = 0; i < length; i++) {
            size_t tail = (queue->head + queue->count) % RD_INPUT_CAPACITY;
            queue->bytes[tail] = (unsigned char)mapped[i];
            queue->count++;
        }
    }
    pthread_mutex_unlock(&queue->lock);
}

ssize_t rd_input_drain(struct rd_input_queue *queue, int master)
{
    int flags = fcntl(master, F_GETFL);
    if (flags < 0) return -1;
    if (!(flags & O_NONBLOCK)) {
        errno = EINVAL;
        return -1;
    }
    ssize_t total = 0;
    pthread_mutex_lock(&queue->lock);
    while (queue->count) {
        size_t contiguous = RD_INPUT_CAPACITY - queue->head;
        if (contiguous > queue->count) contiguous = queue->count;
        ssize_t written = write(master, queue->bytes + queue->head, contiguous);
        if (written > 0) {
            queue->head = (queue->head + (size_t)written) % RD_INPUT_CAPACITY;
            queue->count -= (size_t)written;
            total += written;
            continue;
        }
        if (written < 0 && errno == EINTR) continue;
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (written == 0) errno = EIO;
        pthread_mutex_unlock(&queue->lock);
        return -1;
    }
    pthread_mutex_unlock(&queue->lock);
    return total;
}

size_t rd_input_pending(struct rd_input_queue *queue)
{
    pthread_mutex_lock(&queue->lock);
    size_t count = queue->count;
    pthread_mutex_unlock(&queue->lock);
    return count;
}
