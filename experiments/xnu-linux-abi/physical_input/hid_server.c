#include "hid_server.h"

#include <mach/boolean.h>
#include <stdint.h>
#include <string.h>

/* The macOS SDK exports these IOKit symbols but omits their private C
 * declarations. The callback and server-open shape follow Apple's
 * IOHIDFamily/tools/IOHIDEventSystemMonitor.c. These declarations are an
 * offline prototype; the exact boot-time ABI still needs physical testing. */
extern CFTypeRef IOHIDEventSystemCreate(CFAllocatorRef allocator);
extern boolean_t IOHIDEventSystemOpen(
    CFTypeRef system,
    boolean_t (*filter)(void *target, void *refcon, void *sender, CFTypeRef event),
    void *target, void *refcon, uint32_t options);
extern void IOHIDEventSystemClose(CFTypeRef system, uint32_t options);
extern CFArrayRef IOHIDEventSystemCopyServices(CFTypeRef system,
                                                CFDictionaryRef matching);
extern uint32_t IOHIDEventGetType(CFTypeRef event);
extern CFIndex IOHIDEventGetIntegerValue(CFTypeRef event, uint32_t field);
extern CFArrayRef IOHIDEventGetChildren(CFTypeRef event);

/* Apple IOHIDEventData.h identifies the keyboard field order. The private
 * field base uses event type 3 in the existing VM HID adapter. */
enum {
    RD_HID_KEYBOARD_TYPE = 3,
    RD_HID_KEYBOARD_PAGE = 7,
    RD_HID_FIELD_USAGE_PAGE = RD_HID_KEYBOARD_TYPE << 16,
    RD_HID_FIELD_USAGE = RD_HID_FIELD_USAGE_PAGE + 1,
    RD_HID_FIELD_DOWN = RD_HID_FIELD_USAGE_PAGE + 2,
};

static void keyboard_event(struct rd_hid_server *server, CFTypeRef event)
{
    if (IOHIDEventGetType(event) != RD_HID_KEYBOARD_TYPE) return;
    CFIndex page = IOHIDEventGetIntegerValue(event, RD_HID_FIELD_USAGE_PAGE);
    CFIndex usage = IOHIDEventGetIntegerValue(event, RD_HID_FIELD_USAGE);
    CFIndex down = IOHIDEventGetIntegerValue(event, RD_HID_FIELD_DOWN);
    if (page != RD_HID_KEYBOARD_PAGE || usage < 0 || usage > 255) return;
    atomic_store_explicit(&server->first_keyboard_event, true, memory_order_relaxed);
    rd_input_key(server->input, (unsigned)page, (unsigned)usage, down != 0);
}

static boolean_t filter_event(void *target, void *refcon, void *sender,
                               CFTypeRef event)
{
    (void)sender;
    struct rd_hid_server *server = refcon ? refcon : target;
    if (!server || !server->input || !event) return false;
    keyboard_event(server, event);
    CFArrayRef children = IOHIDEventGetChildren(event);
    if (children) {
        for (CFIndex i = 0; i < CFArrayGetCount(children); i++)
            keyboard_event(server, CFArrayGetValueAtIndex(children, i));
    }
    return false; /* Observe input; do not filter the event stream. */
}

bool rd_hid_server_start(struct rd_hid_server *server,
                         struct rd_input_queue *input)
{
    if (!server || !input) return false;
    memset(server, 0, sizeof(*server));
    server->input = input;
    atomic_init(&server->first_keyboard_event, false);
    server->system = IOHIDEventSystemCreate(kCFAllocatorDefault);
    if (!server->system) return false;
    if (!IOHIDEventSystemOpen(server->system, filter_event, server, server, 0)) {
        CFRelease(server->system);
        server->system = NULL;
        return false;
    }
    CFArrayRef services = IOHIDEventSystemCopyServices(server->system, NULL);
    server->initial_service_count = services ? CFArrayGetCount(services) : -1;
    if (services) CFRelease(services);
    return true;
}

void rd_hid_server_pump(void)
{
    /* Apple's server example runs a CFRunLoop after Open. A future PID 1
     * loop can call this between nonblocking PTY polls. */
    (void)CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
}

void rd_hid_server_stop(struct rd_hid_server *server)
{
    if (!server || !server->system) return;
    IOHIDEventSystemClose(server->system, 0);
    CFRelease(server->system);
    server->system = NULL;
}
