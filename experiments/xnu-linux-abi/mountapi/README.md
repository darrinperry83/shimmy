# Descriptor-based native mounts

This batch implements the tmpfs path used by systemd's credentials filesystem:
`fsopen` (430), `fsconfig` (431), `fsmount` (432), and detached-root
`move_mount` (429). The filesystem is a real Apple tmpfs mount. It has no
temporary pathname and enters the visible mount tree only at `move_mount`.

Filesystem context descriptors use native fileglobs. Duplicate and inherited
descriptors share the context and its mutex. Mount descriptors use the existing
O_PATH backend with a native root vnode and an owner-release callback. Native
`openat`, `/proc/self/fd` reopening, permissions, quotas and data I/O apply to
that vnode; neither a userspace table nor synthetic filesystem data is used.

Root admission requires an owned, chrooted Linux domain. An inherited context
permits parameter construction after a uid drop, matching the Linux reference.
Filesystem creation, reconfiguration and attachment still require mount
authority. Context handles are restricted to their owning domain.

Apple tmpfs initially needs writable initialization and a metadata anchor.
Creation borrows the boot root's metadata without changing its `v_mountedhere`,
initializes the unpublished root's mode and ownership, then uses native
`mount_common(MNT_UPDATE)` for read-only and mount attributes. Publication uses
XNU's existing covered-vnode authorization, mount placement and directory
handoff helpers. The global mount list and domain ownership record are updated
only for an actual attachment.

Unpublished mounts are marked in the existing ownership registry. Linux `..`
lookup remains inside that filesystem: its root is its own parent, and a
nested directory resolves to its actual filesystem parent. The metadata
anchor never becomes a namespace parent. Normal chroot traversal checks
remain in force after publication.

Closing the last context/mount description drops its owned root reference.
An unpublished filesystem is reclaimed through XNU's normal unmount path,
including vnode drain, busy checks and reference barriers. A private argument
skips global-list removal and covered-vnode disconnection for unpublished
mounts; the exported native `dounmount` signature and its existing callers are
unchanged. Busy detached mounts remain valid for reopened files and working
directories. Deferred cleanup retries once per second, outside syscall I/O.
It never forces unmount to satisfy a cleanup counter.

The root-readable counters `kern.rdxnu_fscontexts_live`,
`kern.rdxnu_detached_mounts`, and `kern.rdxnu_mount_cleanup_pending` allow
qualification to require eventual release after the last native reference.

Supported configuration includes size, inode quota, root mode/uid/gid and
read-only reconfiguration. Supported mount attributes include read-only,
nosuid, nodev, noexec, noatime and strictatime. Unsupported options fail rather
than being acknowledged. In particular, `noswap`, `ramfs` and NOSYMFOLLOW are
unavailable: the Apple driver has not established those guarantees. Systemd
has explicit fallback probes for these cases.

`open_tree(OPEN_TREE_CLONE)` can clone a directory in an owned tmpfs, including
the installer's `/run`. It creates a detached native attachment that
`move_mount` publishes. Legacy `mount(MS_BIND)` uses the same native attach
path. Each alias has its own mount ID and shares the filesystem device and
inode numbers with its source. `mountinfo` reports the volume-relative source
directory. A bind remount can mark one alias read-only while other aliases and
the source stay writable. Source mount restrictions still apply.

This implementation covers nonrecursive directory binds in owned tmpfs and
ordinary reads, writes, file and symlink creation, truncation, removal, and
mode and ownership changes within them. `MS_PRIVATE` is already the
attachment's propagation mode. Namespace propagation groups, other backing
filesystems, individual file binds, renames and memory mappings through the
alias remain outside this batch.

## Private mount views

Private mount views are off by default while systemd's service sandboxing still
requires additional mount semantics. The VM fixture temporarily enables
`kern.rdxnu_linux_mount_namespaces` to exercise them. When enabled, a
single-threaded process with Linux mount authority can use
`unshare(CLONE_NEWNS)` to snapshot its domain's Linux-owned mount attachments.
Ordinary fork shares that view, while another unshare takes an independent
snapshot. New tmpfs and bind attachments in a private view stay out of XNU's
global mount list and vnode mountpoint cache. Path lookup and proc mount
reports select the caller's or target process's view as appropriate. The
fixture synchronizes with a native Darwin process to verify that the private
attachment is invisible during its lifetime.

`MS_BIND | MS_REC` builds a private clone of the source directory and its
visible Linux mount attachments before publishing them together. A Linux view
can bind its own APFS root volume and mounts it already owns. The aliases
share the original filesystem data and preserve each mount's restrictions.
Lazy unmount removes the whole cloned branch from the view while open files
keep their native references.

Private views can also bind individual regular files and Linux-owned
character-device vnodes over existing file mountpoints. The device keeps its
Linux identity and uses the source vnode's operations, including the
`/dev/full` write behavior. Recursive binds retain these file attachments.

`MS_MOVE` reparents an attached branch inside the current private view. The
mount ID, nested mounts and open files are preserved. Snapshots keep their
own mountpoints, and name lookup, mountinfo, getcwd and proc fd paths follow
the current view. A private mount can move onto `/`, with the caller retaining
its current root until it changes directory root with `chroot`. Moving the
current root itself and attached descriptor-based moves remain pending.

Private bind attachments support recursive read-only and no-execute
attributes through `mount_setattr`, and individual changes through bind
remounts. XNU checks both restrictions for the current view and reports them
in mountinfo and statfs. A sibling view retains its own flags. The native
remount path also supports a private tmpfs when its attachment owns the
filesystem exclusively.

Regular files opened through a bind use the original vnode pager for private
mappings and read-only shared mappings. Remount restrictions limit both the
requested protection and later `mprotect` calls. Writable shared mappings
through binds still need write-mapping accounting for the attachment lifetime.

`MS_SHARED` assigns peer groups to private attachments, including descendants
selected by `MS_REC`. Namespace snapshots join the same groups. A new mount or
lazy unmount beneath a shared parent propagates to its peer attachments in
other views. `MS_PRIVATE` disconnects the selected attachments. `MS_SLAVE`
on a private mount leaves it private. Bind and move operations that would
create additional peer attachments at different vnodes, and one-way
propagation from a master mount, remain pending.

Native vnodes retain the shared filesystem data. Lazy unmount removes the
attachment in the current view while open descriptors and other views keep
their references. Native mounts inherited from the outer system remain
available. Inherited Linux attachments currently share their native mount
attributes and pin their roots, which can keep a parent mount busy. Mount
namespace creation through clone or combined namespace flags, setns,
additional per-view remount flags, and pivot_root remain pending.

The service-login extension implements `umount2(MNT_DETACH)` for an owned leaf
tmpfs or tmpfs clone, including the no-follow flag. It disconnects native publication and
global enumeration, preserves old open files/cwd, and permits a replacement at
the same target. Deferred cleanup never disconnects the replacement. Guest
mount/move/unmount commands share a topology mutex; ordinary I/O does not.
Unpublished roots cannot escape through `..`, and getcwd reports ENOENT.

Recursive detach of globally published mounts and reattaching a mount
descriptor that has already been attached remain unsupported. The old covered
vnode is retained as a metadata anchor until the
detached filesystem is reclaimed, so it can keep the former parent filesystem
busy longer than Linux does. Complete detached-tree/parent lifetime semantics
remain unqualified. The leaf lifecycle supports systemd's credentials
replacement fallback and is checked separately from full mount-ABI claims.

## Validation

`python3 mountapi/verify.py` builds one Linux ELF and runs it in the pinned
Arch root on a real Linux kernel. `python3 mountapi/diagnose_vm.py` runs the
same ELF under an audited VMAPPLE candidate and records native cleanup counts.
The probe checks invalid state/flags, descriptor duplication and CLOEXEC,
privilege after fork/uid drop, root mode, proc-fd reopening, filesystem identity
across attachment, contents, enforced read-only writes, page/inode quotas,
detached file/cwd lifetime and repeated context cleanup. Runtime evidence must
match the current source audit and fixture hashes.

The uid-drop fixture also required exposing Linux `setuid` and `setgid` via
XNU's native calls. Saved IDs, MAC checks, security tokens and set-id taint
remain native. The fixture checks all three IDs and denied root restoration.
This does not implement the other Linux credential or capability operations.
The Arch-loader syscall entry now refreshes XNU's cached thread credentials
before dispatch. Its SVC selection occurs before Darwin's normal refresh;
without this explicit call a previous uid drop could leave VFS authorization
using stale root credentials. The probe checks both denied mount authority and
denied fresh opens of a root-only inode after the drop.

Passing these contracts is not full systemd init, login, networking, an
installer boot or physical hardware qualification. See the evidence manifest
for the precise tested kernel and retained logs.

Checkpoint `AABED527-FC10-314A-B59A-70BA3941D039` passes the expanded native
probe and all 27 default / 28 experimental contract groups. The experimental
spawn gate is restored to zero, and all nine tracked resource counts converge
to zero. Original getty passes credentials creation, read-only setup and
attachment on its first attempt, then exits 218/CAPABILITIES. On restart it
also encounters unsupported lazy unmount. See [evidence.json](evidence.json).
