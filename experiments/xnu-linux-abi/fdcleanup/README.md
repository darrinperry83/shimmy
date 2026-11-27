# Descriptor cleanup and filesystem writeback

Linux `close_range` (AArch64 436) walks the actual native descriptor-table bounds,
skips holes, supports inclusive ranges and `UINT_MAX`, and uses native close for
fileproc/fileglob and knote cleanup. `CLOSE_RANGE_CLOEXEC` sets native per-slot
close-on-exec flags. The current Linux fork and shared-map spawn paths give each
process its own native descriptor table, so `CLOSE_RANGE_UNSHARE` already has
the requested isolation. Multiple native threads are rejected until Linux
thread and shared descriptor-table semantics are implemented.

The existing epoll limitation on closing a watched, aliased file description
remains explicit: the entire range is preflighted and returns `EOPNOTSUPP`
before changing any descriptors. Guarded native descriptors are also rejected
before closing. Neither restriction is silently bypassed by bulk close.

Linux `sync` (AArch64 81) uses the native mount iterator and filesystem sync
callback with `MNT_WAIT`. Darwin's asynchronous `sync` remains unchanged.
This delegates APFS writeback to Apple's filesystem implementation. File
write/readback tests do not establish power-loss durability, and this batch
does not implement `syncfs` or `sync_file_range`.

`verify.py` builds one ordinary glibc-linked ELF against pinned Arch userspace
and runs it on Linux as root and UID 65534. The reference host kernel is recorded
separately from the container image. `diagnose_vm.py` runs those same bytes on
the guarded, case-sensitive VM APFS root and verifies native object cleanup.
The fixture checks invalid flags/ranges, holes, unbounded upper ranges,
close-on-exec through actual exec, fork isolation, eventfd/epoll/pidfd cleanup,
epoll interest retirement when an FD is reused, and write/sync/reopen/readback.

Candidate `A6532A40-E77D-3BE4-B135-E2D9762D4293` passes the same fixture as root
and UID 65534 on XNU. All 20 qualification groups pass with zero final cleanup
counters. [evidence.json](evidence.json) binds the exact fixtures, source audit
and captured logs. The original systemd executors no longer fail at descriptor
cleanup: several next fail while setting `RLIMIT_MEMLOCK`; others need credential,
group or OOM-adjustment interfaces. This is not full systemd init boot or general
Linux descriptor compatibility. Write/sync/readback is tested on the guarded
native APFS root; power-loss durability and other filesystem backends are not.
