# Physical Arch bootstrap candidate

`rdxnu_init.c` is the proposed native process 1 for the isolated T6020
DEVELOPMENT kernel. It is an **unbooted candidate**. Build and inspect
it with `python3 physical_bootstrap/build.py`; the script never installs files,
mounts volumes, or changes boot policy. It writes
`out/physical-bootstrap/rdxnu-init` and `out/physical-bootstrap/receipt.json`.
The verified binary is staged on the isolated test System at `/sbin/rdxnu-init`.

The candidate reads `/rdxnu/physical-root-handoff.conf` on the small System
volume. It requires the exact recorded container UUID, a well-formed uppercase
Arch volume UUID, `/rdxnu/arch-root` as the mountpoint, and the pinned archive
hash. IOKit resolves the volume UUID to its current BSD name and checks its
APFS container and case sensitivity. The BSD name is never persisted. It then
uses `/sbin/mount_apfs` to mount the volume and verifies the mounted device,
APFS volume UUID, enabled ownership, deployment marker, package/file
verification counts, and SHA-256 of the original Arch Bash, systemd, and ELF
interpreter. It first runs pinned Arch Bash with `--version` in a short lived
Linux-domain child. Only exit 0 with the expected version output emits
`RDXNU_INIT ARCH_ELF_COMMAND_PASS`; a 15-second timeout or any failed check
stops before systemd. It then starts original systemd in another child after
`chroot` and Linux-domain admission. Native PID 1 remains to pump the PTY
output to `/dev/console` and report child exit. There
is **no console input bridge**: a physical login is not yet usable. The child
opens an O_RDWR PTY slave on fd 0 for the kernel's command-2 domain admission,
and the bootstrap checks that it supports termios. Errors are printed as
`RDXNU_INIT` milestones; after the Arch volume
is mounted the last milestone is also written to `/.rdxnu-boot-status` on that
volume.

## Device setup

XNU's `bsd_init` calls `devfs_kernel_mount("/dev")` before process 1, but
ignores its return. `kernel_mount` requires that mountpoint to exist; it does
not create `/dev`. An empty `/dev` is staged on the test System; the bootstrap
requires a real devfs mount with character nodes for
`console`, `null`, and `ptmx` before it uses any disk node. Failure stops PID 1
with a diagnostic status.

The Arch archive's `/dev` directory is empty. After the Bash proof, the
bootstrap attempts a second native devfs mount at `/rdxnu/arch-root/dev`,
validates its nodes, and only then starts systemd. XNU's devfs source supports
multiple independent mount planes, but this physical mount is untested. Linux
systemd may later mount its own devtmpfs over it; that transition also needs
a boot test.

On ARM, XNU's `/dev/console` read path receives serial input only when
`SERIALMODE_INPUT` is enabled. No HID-to-console input path was found in the
pinned source. Host O_RDWR console and PTY termios checks pass, but they do not
prove built-in or USB keyboard input on this Mac. The launcher forwards only
PTY output to `/dev/console`.

## Qualification state

The candidate is staged for a **controlled first physical attempt**, not
qualified as bootable. The test System now has `/sbin`, `/rdxnu`, `/dev`,
`/usr/lib/dyld`, `/sbin/mount_apfs` and all 13 arm64e dyld cache files.
All 18 staged assets and receipts verify, and the test System is read-only.
The
launcher itself directly loads IOKit, CoreFoundation, and libSystem. On the
recorded host, `mount_apfs` additionally loads APFS.framework and libutil.
Building, signing and staging the launcher do not prove that early process 1
can load the cache or mount the Arch root. Those remain first-boot gates.

`--check-handoff FILE` only parses the handoff. `--lookup FILE` also queries
IOKit and rejects a case-insensitive volume. `--check-marker MARKER HANDOFF`
checks the deployment record, and `--check-binaries ROOT` verifies the
pinned Bash/systemd/interpreter files. `--check-mounted PATH UUID` checks a mounted
APFS volume's UUID and ownership flag. `--check-native-devfs` checks the host
devfs nodes; `--check-native-tty-interfaces` temporarily opens and closes a
PTY and checks the console TTY interface. These host checks do not prove early
boot or physical keyboard input.
Both `--check-native-devfs` and `--check-native-tty-interfaces` passed on the
recorded Mac14,5 host. That confirms the host exposes the expected devfs nodes
and PTY/console TTY calls; it does not qualify their behavior as process 1.
The actual mount/exec path requires root **and PID 1**, so an
ordinary host invocation cannot exercise it. Read-only host checks against
the deployed `RDXNUArch` volume passed `--lookup`, `--check-binaries`,
`--check-marker`, and `--check-mounted`: IOKit resolved its UUID and confirmed
case sensitivity, and the pinned Arch files and mounted UUID matched. These
checks do not establish early-boot IOKit availability, mount, or Linux ELF exec.

Successful `ARCH_ELF_COMMAND_PASS` would prove that the pinned Arch Bash and
its ELF interpreter executed on this kernel. It would not prove a complete
Arch systemd boot. The VM personality has reached original Arch systemd and a
login shell, but a full systemd/service boot remains unqualified.

The local closure analysis found 163 transitive images for the native launcher
and mount helper together. 160 have no standalone file; the 13 arm64e cache
files total 5,800,706,048 bytes. The mount helper adds no hard images beyond
the launcher's closure, so replacing it with a private `mount(2)` call would
not remove the dyld/cache dependency. The files are staged and hash-verified,
but the early boot cache lookup remains untested.
