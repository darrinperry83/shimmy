# Native installer mount support on XNU

The opt-in `--with-linux-mounts` profile layers on the core PID/domain variant.
It uses the original Apple tmpfs driver already present in the stock driver
collection. XNU owns vnodes, mount publication, memory-backed file data,
credentials, resource accounting and normal busy-unmount checks. A successful
Linux mount must create an actual VFS mount; no directory is relabeled as tmpfs.
Native runtime qualification is recorded separately in evidence.json when proven.

`statx` accepts AT_STATX_DONT_SYNC for the local metadata query and reports
STATX_ATTR_MOUNT_ROOT from the held native vnode, including fd/AT_EMPTY_PATH
queries. Regular mount IDs come from native VFS IDs; they may be reused after
unmount. This does not advertise STATX_MNT_ID_UNIQUE. Explicit forced metadata
synchronization remains unsupported. Linux statfs/fstatfs copy real native
counters, filesystem identity and supported flags, including TMPFS_MAGIC only
when the descriptor/path belongs to an actual tmpfs mount.

The first writable mount subset supports size (bytes/k/m/g or up to 100% of
physical memory), nr_inodes, mode, uid and gid. Native tmpfs is explicitly
case-sensitive. Mount flags include read-only, nosuid, nodev, noexec, noatime and
strictatime. Root inode options are applied before publication using VNOP_SETATTR;
ordinary path-based attribute-change events cannot run before publication.
The driver argument ABI is marshaled into a short-lived anonymous user mapping
rather than overwriting guest stack space. Native callers and driver layouts
remain unchanged. The profile adds the missing EBUSY, EXDEV, EMLINK and ENOTEMPTY errno
mappings; busy mounts must report Linux EBUSY rather than generic EIO.

Mount/unmount require native root credentials and an owned, chrooted domain.
There is no separate mount namespace yet. Unmount is restricted to actual owned tmpfs/proc/sysfs
roots and normal busy checking; lazy/force/expire semantics, bind mounts,
propagation, filesystem-specific remount options and the new fd-based mount API
remain pending. Generic remount flags use native mount_common/VFS_MOUNT update
with ownership checks; they preserve inode data and mount identity. Unknown
filesystems/options and unsupported operations must fail rather than report a
mount that did not occur. Unlimited sizing, >100% sizing, additional Linux
quota/NUMA/hugepage options and relatime equivalence are not qualified. The
memory overlay now permits native file-backed MAP_SHARED; the fixture qualifies
shared tmpfs mappings across fork, not arbitrary filesystem mmap compatibility.

`probe.c` is the same static AArch64 Linux ELF on both kernels. It checks actual
mount-root observations and IDs, statfs counters, hidden/revealed underlying
files, case-distinct names, O_PATH/fstatfs, busy unmount, shared mappings and
read coherence across fork, open/unlinked lifetime, space/inode exhaustion,
requested ownership/modes, simultaneous mounts, read-only enforcement and
fresh storage after unmount/remount. `run.c` maintains the native supervisor,
checks the actual mounted filesystem, and forces a uid/gid 65534 permission and
sticky-directory check before releasing the Linux child. That native control
requires XNU EACCES (Linux reference EPERM) for sticky deletion denial, matching
each host kernel's authorization ABI; it never accepts a successful deletion.
Failure cleanup is
confined to the disposable fixture's temporary directories.

```sh
python3 experiments/xnu-linux-abi/mounts/verify.py --linux-reference
python3 experiments/xnu-linux-abi/build_vm_baseline.py --no-lto --no-bti --with-linux-mounts
python3 experiments/xnu-linux-abi/link_vm_baseline.py --no-lto --no-bti --with-linux-mounts
python3 experiments/xnu-linux-abi/stage_vm_variant.py mounts
# Install and boot the named stage in the disposable VM, then:
python3 experiments/xnu-linux-abi/startup/verify_runtime.py <staged-name>
```

The Linux reference is privileged only inside its disposable container so it can
perform real mounts. Its successful result does not promote the native gate.
The core proc backend is a registered native VFS with domain PID directories,
self, status, comm and initial UID/GID maps. It is not complete procfs. Native
host root retains VFS administration; other Linux domains are denied access.
Directory conversion preserves native offsets, including Apple tmpfs whose
individual d_seekoff fields are zero. The bounded single-record fallback uses
the driver's real end offset and never synthesizes seek cookies. The same Linux
reference also checks long names, short buffers and copy-fault cursor retention.

Original systemd startup is captured separately. Complete procfs, sysfs/devices, mountinfo,
complete service-manager boot, installer boot and networking remain independent
requirements. Persistent Arch storage uses the separately selected case-sensitive
APFS volume design in ../installer/README.md; tmpfs is not an installation image.


The expanded batch adds an ownership index for real published native mounts;
it holds no permanent native mount references. Native mount iteration and busy
locks protect each reporting operation. `/proc/self/mountinfo` and `mounts`
render live vnode paths relative to chroot, with native mount/parent IDs and
escaped names. Enclosing native mount roots outside chroot are omitted, matching
Linux path filtering. The selected APFS volume root is a real visible filesystem
root. Namespace attachments, propagation groups and bind roots are not invented.

Proc self fd links resolve terminal path following to a held native vnode in
namei. This preserves unlinked-file reopening and independent new file offsets;
readlink and no-follow metadata still address the link. Descriptor enumeration
reads XNU's fd table under its lock. This is a bounded self/vnode subset: other
PID access policy, socket/pipe link text and full nonterminal magic links are
not qualified. Ordinary native open authorization remains active after following.

The registered rdsysfs backend shares native vnode lifecycle and exports actual
Mach processor IDs/state at devices/system/cpu/{online,present,possible}, plus
runtime mountpoint directories. It does not advertise a complete Linux driver
inventory, device hotplug, cgroup controllers or EFI/security features. These
require their respective backends. The full-root systemd diagnostic is captured
separately in ../installer/evidence.json and retains a failed full-init gate.

Network device links under `/sys/class/net` resolve to device directories
backed by live XNU interfaces. The interface index, link type, hardware address,
flags, MTU and carrier state use the same native interfaces as rtnetlink.
Writing an `add` or `change` action to the device's `uevent` file emits a
domain-local netlink event. The event carries the interface properties and the
synthetic UUID supplied by stock `udevadm trigger`.

Run `python3 mounts/net_sysfs_probe.py INTERFACE --coldplug` inside a disposable
Arch environment with sysfs mounted and the selected interface up. The probe
compares sysfs with stock `ip` and `udevadm` and checks the resulting event.

## Core devices and terminal mounts

`devtmpfs` now selects a native `rddevfs` backend with Linux device metadata
and real native dispatch for null, zero, full, random, urandom, console and tty.
Its bounded mutable namespace supports directories, symlinks and metadata;
regular-file creation, arbitrary mknod, rename and complete hotplug are pending.
Apple tmpfs rejects special-device creation, so device nodes use their own native
VFS rather than modifying the Apple tmpfs driver or reporting fabricated nodes.
Native lookup is pinned explicitly to the kernel's root for the allowed driver
nodes; native driver major numbers never come from Linux's device numbers.

`devpts` creates per-mount PTY instances backed by XNU's clone allocator and line
discipline. The fixture covers allocation limits, independent numbering, lock
state, slave permissions, native canonical/raw I/O, window size, child session
attachment, `/dev/tty`, and close/unmount cleanup. Linux ioctl calls retain native
fileproc ownership and native descriptor-lock requirements. The terminal select
path preserves the Linux trap stack when blocking and restores temporary native
signal masks. Unsupported signal numbers and caught Linux signal handlers remain
explicit failures. Full job control and full devtmpfs compatibility stay false.

See [../terminal/README.md](../terminal/README.md) for the separate original Arch
Bash and Apple display/HID integration gates.

The sysinfo candidate projects XNU host VM statistics, usable RAM, allocated
swap, continuous uptime and scaled native load averages into Linux's 112-byte
AArch64 layout. Owned domains count their live native members. XNU has no Linux
buffer pool or NR_SHMEM accounting; those fields are zero rather than estimates
of file cache or all shared mappings. ARM64's separate HIGHMEM fields are zero.
This is a bounded native statistics view, not complete Linux memory-accounting
compatibility. The reference fixture checks layout, copy faults and bounds;
its native supervisor also compares reported usable RAM with XNU's sysctl.

## Domain boot command line

`/proc/cmdline` reads the owning domain's boot profile and includes the Linux
trailing newline. With no supplied profile it contains only that newline.
Darwin boot arguments are not projected into the Linux command line. Runtime
mounts retain the owning domain metadata until unmount, including after init
has exited; native root can still inspect and clean up those mounts.

The root native bootstrap leader may set `kern.rdxnu_linux_cmdline` before ELF
exec. The bounded value permits at most 4094 bytes and rejects embedded NUL and
control characters. Linux processes and other domain members cannot alter it.
The diagnostic `installer/diagnose_vm_root.py --console --cmdline '…'` supplies
an explicit profile without modifying the original Arch systemd binary.
This interface supplies data; it does not implement arbitrary Linux boot options.
