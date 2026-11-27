# Complete installer mount batch

The current user request includes all mount support needed by the prepared Arch
installer and its real systemd units. The tmpfs regression is one prerequisite;
it does not complete this batch. The expanded native tmpfs/path/core-proc/sysfs/reporting/remount gate
passes on `34F18604-CFA8-3DA1-B2E6-980A7EA43371`; see [evidence.json](evidence.json).
No complete mount API, full mount batch, unit boot or installer pass has been recorded.

`inventory.py` reads the hash-verified installer archive and records its mount
units and filesystem-isolation directives without extracting root files. Keep
that inventory alongside the original systemd 262 early-mount table, and test
the resulting mount graph together. Declared unit settings include conditional
and inactive units, so the inventory is a requirement input, not proof that all
listed settings execute during a given reference boot.

The full installer root is now deployed on the selected case-sensitive APFS
volume in the disposable VM. Original systemd mounts proc, sysfs, run and shm
there, then exits at the missing devtmpfs/cgroup2 backends. The native supervisor
records actual filesystem boundaries and cleans them; this is not namespace
teardown or unit-boot qualification.

## Shared machinery

Both mount(2) and the fd-based mount API must use one set of filesystem option
validation, credentials, mount identity, ownership and publication operations.
Native fileglob lifetime must own filesystem-context descriptors; dup/fork/exec,
CLOEXEC, failed configuration and close must not leave descriptor-number shadow
entries. Detached trees must remain unpublished until move_mount succeeds.

Mount attachment, namespace membership and the underlying filesystem are
different objects. Bind mounts share the underlying vnode data, while mount
IDs and per-mount flags describe the attachment. Namespace clones must not
duplicate file contents or alter the Darwin/global mount view. A native mount
reference cannot be held indefinitely by a tracking table: dounmount drains
those references before freeing its native mount.

Required operations are mount/unmount, bind and recursive bind, remount and
per-mount attributes, move/open_tree, filesystem contexts, private/shared/slave/
unbindable propagation, and namespace copy/join/lifetime. Ordinary busy unmount,
lazy detach, open descriptors/mappings, nested mounts, concurrent close/unmount,
domain death and restart need common lifecycle tests. Retain XNU credentials,
MAC checks, native vnodes, VM objects, driver operations and process scheduling.

Mountinfo, mounts, statx and statfs must describe the same live graph. Reporting
must include root-relative paths, escaped names, parent IDs, bind roots, mount
flags, superblock flags and propagation groups without exposing host paths.
Opening a descriptor through a bind attachment must preserve that attachment's
identity and lifetime even when its underlying vnode is shared.

## Filesystem backends

| Surface | Required behavior |
| --- | --- |
| `/proc` | Native-domain PID views, self/thread-self and fd links, status/stat/maps/auxv, mount reporting and real read/write policy for supported control files. |
| `/sys` | A kernel-owned view of actual available native devices and supported kernel interfaces; no invented Linux driver/device inventory. |
| `/dev` | Correct Linux device identities, actual native device dispatch, ownership, hotplug and console/null/zero/random/tty access. Mounting Apple's devfs alone does not establish Linux devtmpfs compatibility. |
| `/dev/pts` | Native PTY allocation with instance membership, ptmx, slave names, ownership/modes and teardown. |
| `/run`, `/tmp`, `/dev/shm` | Real memory-backed mounts, limits, ownership, permissions, mapping coherence and mount lifetime. |
| `/sys/fs/cgroup` | Actual process membership and hierarchy/events/lifetime. Advertise controllers only when their resource policy is implemented and enforced. |
| Persistent root | Selected case-sensitive APFS volume; check volume/container UUID and actual mount before deployment or boot. |

Systemd's optional securityfs, pstore, efivarfs and bpf attempts must retain
their real feature availability and errors. They must not be acknowledged as
mounted filesystems when their underlying feature is absent. The installer does
not run on an EFI Linux kernel, and that distinction must remain observable.

The shim supplies useful ABI contracts and regressions in `src/syscalls.c` and
`src/syscalls_ext.c`. Its directory materialization, placeholder mount fds and
no-op mount successes are not suitable implementations for this native batch.
In particular, stock Apple bindfs forces read-only behavior and checks a private
entitlement, so it cannot silently stand in for general writable Linux binds.

## Qualification

Run one Linux reference suite for the complete batch, then one native regression
and installer-boot suite for each coherent implementation build. Diagnose a
specific failing operation before changing policy. The native gates require
actual filesystem behavior, isolation and cleanup, plus the full systemd unit
graph; presence of directories, mount labels or process startup is insufficient.

Sources: [systemd 262 mount setup](https://raw.githubusercontent.com/systemd/systemd/v262/src/shared/mount-setup.c),
[Linux filesystem context API](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/filesystems/mount_api.rst),
and the pinned XNU source/Apple tmpfs binary used by this experiment.
