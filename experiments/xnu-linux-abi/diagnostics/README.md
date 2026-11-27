# Temporary abort tracing

`abort_trace.c` is an investigation aid for the pinned VM userspace. It is not
installed by the normal boot path. Its hardcoded loader offsets are valid only
for libc SHA256 `6ab264fb4e8df9942b0fb75b48fcd5c30b2f081d8dfaa6c25d7be1d3fce5b2ab`.
Do not use it against another version.

The diagnostic interposes abort/assertion and changes termination; its output
cannot qualify the unmodified application. The original launcher was restored
and the preload removed after each run.

The captured assertion is `clock_gettime(map_clock_id(clock_id), &ts) == 0` in
systemd's now(). A wrapper observed an invalid errno value, -1, on CLOCK_MONOTONIC.
A direct retry succeeds. The kernel return path still needs investigation.
