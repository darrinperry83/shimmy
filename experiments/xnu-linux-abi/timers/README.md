# Native realtime timerfd

The timerfd backend uses XNU thread calls, calendar/absolute/continuous clocks,
file descriptors, wait queues and knotes. Relative realtime timers keep an
absolute-clock deadline, so setting the calendar does not change their duration.
Absolute realtime timers retain their calendar deadline and are rescheduled
when the native calendar steps. CANCEL_ON_SET readers get ECANCELED, and their
existing epoll registration becomes readable.

The optional reactor overlay adds a generation at the native calendar update
boundary under its existing lock. Notifications run after the clock spin lock
and interrupt state are restored. Timer arms read the calendar and generation
together to distinguish an arm before a step from an arm after it. Initial
calendar setup has no BSD timer objects and takes no timer registry lock.
Timer close removes its registry entry before destroying its thread call.
The descriptor counter lock and per-timer command mutex serialize reads,
expiration, rearming and cancellation. Registry traversal happens on calendar
notifications; ordinary expiration uses the timer's own lock.

Run `python3 timers/verify.py --linux-reference`, then
`python3 timers/diagnose_vm.py` against the matching source-audited candidate.
The identical raw ELF exercises relative/absolute expiry, a normal absolute
expiry after a forward clock step, relative-duration preservation across steps,
TIME_T_MAX saturation, two independent cancellation events, epoll readiness,
blocking cancellation read, clearing readiness, rearm and descriptor cleanup.
The native supervisor checks VMAPPLE virtualization before changing the guest
clock, and restores the original offset using elapsed monotonic time. The Linux
reference runs in the disposable privileged Docker VM. These are clock tests;
do not run the supervisors in a production environment.

The evidence qualifies the exercised core contracts only. Alarm clocks that wake
the machine remain unsupported. Suspend/resume, fine-grained NTP adjustment,
periodic realtime corner cases, cancellation/arm stress races, ioctl extensions,
and the complete timerfd ABI are not qualified. This does not establish full
systemd unit boot or physical hardware support.
