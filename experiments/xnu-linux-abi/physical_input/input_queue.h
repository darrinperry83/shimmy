#ifndef RDXNU_PHYSICAL_INPUT_QUEUE_H
#define RDXNU_PHYSICAL_INPUT_QUEUE_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "../terminal/keyboard.h"

/* Callback and PTY polling may run on different threads. Enqueue a whole key
 * sequence or drop it; the nonblocking drain may deliver it in parts. */
#define RD_INPUT_CAPACITY 1024

struct rd_input_queue {
    pthread_mutex_t lock;
    struct rd_keyboard keyboard;
    unsigned char bytes[RD_INPUT_CAPACITY];
    size_t head;
    size_t count;
    uint64_t key_events;
    uint64_t dropped_sequences;
};

int rd_input_init(struct rd_input_queue *queue);
void rd_input_destroy(struct rd_input_queue *queue);
void rd_input_key(struct rd_input_queue *queue, unsigned page, unsigned usage,
                  int down);
/* The PTY master must be nonblocking. Returns bytes written or -1 on error. */
ssize_t rd_input_drain(struct rd_input_queue *queue, int master);
size_t rd_input_pending(struct rd_input_queue *queue);

#endif
