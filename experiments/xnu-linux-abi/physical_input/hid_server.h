#ifndef RDXNU_PHYSICAL_HID_SERVER_H
#define RDXNU_PHYSICAL_HID_SERVER_H

#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <stdatomic.h>

#include "input_queue.h"

/* Offline integration prototype. No caller in the staged native PID 1. */
struct rd_hid_server {
    CFTypeRef system;
    struct rd_input_queue *input;
    CFIndex initial_service_count;
    atomic_bool first_keyboard_event;
};

/* Returns false if the event server cannot be opened. Systemd should remain
 * able to start if a future PID 1 integration encounters that failure. */
bool rd_hid_server_start(struct rd_hid_server *server,
                         struct rd_input_queue *input);
void rd_hid_server_pump(void);
void rd_hid_server_stop(struct rd_hid_server *server);

#endif
