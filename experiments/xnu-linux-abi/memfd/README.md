# Anonymous native tmpfs files and byte-I/O seals

This first implementation targets systemd's serialization files. It reuses
Apple's tmpfs vnodes, fileglobs, byte I/O, resizing and page cache. One private
backing mount holds the native boot root as a metadata anchor, as required
by the Apple driver, but never changes that vnode's mounted-here pointer or
enters a pathname namespace. It does not pin the Arch install volume. New inodes are unlinked before their descriptor is published. No
file in the Arch root or macOS volume backs their data.

The root bootstrap initializes the backing filesystem lazily. Subsequent
creation uses native caller credentials on its private mode-1777 root. Its
aggregate quota is half native RAM with half the native page count as its
inode quota. This initialization policy and quota are implementation limits,
not a complete Linux shmem resource policy.

A per-object mutex serializes seals with native writes and truncation. The
native fileglob owns that mutex and seal state, so dup, fork and fileport
references retain the same enforcement. Native final close releases the vnode
and the seal object. Ordinary Darwin vnodes keep their native operations.

Supported creation flags are the older MFD_CLOEXEC/MFD_ALLOW_SEALING contract.
Newer execution flags are rejected with EINVAL, allowing systemd's explicit
old-kernel fallback. F_SEAL_SEAL, SHRINK, GROW, WRITE and FUTURE_WRITE apply to
byte operations. A descriptor created without ALLOW_SEALING starts sealed
against adding more seals. Unknown seal bits return EINVAL.

Private and shared data mappings use the native vnode pager. The seal mutex
serializes mapping admission with adding seals, and native UBC accounting
blocks F_SEAL_WRITE while the vnode can still have writable shared mappings.
UBC can retain that indication until the last mapping is gone. If the native
pager fails to report a writable mapping, F_SEAL_WRITE remains unavailable on
that file. Both write seals reject new writable shared maps and remove the
maximum write protection from new read-only shared maps. F_SEAL_FUTURE_WRITE
keeps already admitted mappings usable. Executable memory mappings and
proc-fd reopen remain unsupported.

`verify.py --linux-reference` builds the identical raw AArch64 ELF and runs it
in the pinned Linux container. `diagnose_vm.py` requires a live matching kernel
UUID, exact fixture hashes and a fresh source audit. A Linux-only pass does not
qualify the native backend or full systemd init boot.

Integration hooks live in `memfd_prepare.py`: native vnode write (after offset
selection), fd truncate, mmap validation, native fcntl validation, and proc-fd
resolution. Each hook checks the owned fileglob operations identity. This keeps
seals effective through native byte-I/O entry points without changing vnode,
fileglob, driver, scheduler or VM structure layouts. No generic mount reporting
entry is added for the anonymous backing mount.

The shared fixture checks mapped writes across fork and descriptor reads,
F_SEAL_WRITE rejection while writable maps exist, and a successful seal after
unmapping. It also checks that `mprotect` cannot add write access to a sealed
shared map, and that writes to a private map leave the file unchanged. The
native-only fixture checks that executable mappings are rejected.

The existing shim contract and tests were reviewed in `src/syscalls_ext.c`
(`do_memfd_create`), `src/syscalls.c` (seals and ftruncate), and
`src/test_syscalls_ext.c`. The byte-I/O/seek/resize contract carries over.
The kernel backend replaces the shim's pathname temporary files and per-fd
seal table with private native tmpfs vnodes and state owned by the shared native
fileglob. A successful WRITE seal is enforced by native byte writes. Newer
creation flags remain rejected until their semantics are implemented.

The same fixture also exercises native pread64/pwrite64 on an ordinary file:
positioned I/O preserves the shared offset, invalid pointers/offsets/descriptors
return their Linux errors, and pipes and O_PATH descriptors reject data I/O.
The native-only constraints fixture requires O_APPEND positioned writes to
return EOPNOTSUPP: XNU's positioned-append rule differs from Linux's. Full
positioned-I/O limits and append support are not qualified.

The native parent additionally checks positioned append before starting Linux:
Darwin retains its normal overwrite-at-offset behavior, while the Linux
reference appends and retains the shared offset. Both controls must pass.
The XNU diagnostic also requires `kern.rdxnu_memfd_live` to return zero after
all three runs. [evidence.json](evidence.json) records the qualified kernel and
hashes; full init remains false.
