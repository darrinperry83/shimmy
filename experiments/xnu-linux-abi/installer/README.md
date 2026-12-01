# Full init boot and Arch installer

The acceptance target is original Arch Linux ARM systemd completing a real boot
into a usable installer on the XNU Linux personality. Individual syscall tests,
a callback loop, a tiny service target or an exported package root do not satisfy
that target. They remain regressions and preparation steps.

The selected persistent-storage design is a **native case-sensitive APFS volume
inside the existing macOS APFS container**, mounted at the chosen Arch root
location. It shares container free space with macOS and does not require a new
partition or a filesystem image. The installer/recovery root and installed Arch
root retain separate paths. No volume has been created or populated by this
selection. Ordinary package updates remain in-place pacman transactions.

The archive preflight found 64 ASCII case-colliding filename pairs, so a plain
directory on case-insensitive Data cannot preserve this package root. Reproduce
with `python3 experiments/xnu-linux-abi/installer/check_directory.py`. That
preflight is archive evidence; the selected APFS storage still needs a native
round-trip test for names, modes, numeric ownership, symlinks and hard links.
Linux ACL/xattr/capability behavior needs separate ABI qualification.

The installer must persist the APFS volume UUID and expected container identity.
Boot/recovery must mount that exact volume, verify its case-sensitive format and
actual mount identity at the root path, then bind the selected root to the Linux
domain. A missing, wrong, or unmounted volume must stop root deployment/boot;
never fall back to the directory underneath its mountpoint. The same check must
protect reinstall operations, which must identify the Arch target separately
from macOS System/Data/Preboot/Recovery volumes. This is a design requirement,
not an implemented boot or installation gate.

The usable milestone requires all of: full native systemd unit boot, interactive
console input and job control, working network/DNS/HTTPS, a verified package
transaction into the selected directory, and a subsequent boot of that installed
root. Neither an unpacked root nor active network services alone count. Reuse
the shim's behavioral tests where applicable, while selecting implementations
around XNU's native facilities. Ordinary installed package updates remain pacman
transactions; downloaded root archives serve live installation and recovery.

The first root capture contains 172 packages and 381 packaged systemd unit
files. Its real Linux PID 1 reference reaches the installer target with 114
active units and no failures, including journald, D-Bus, logind, udevd, console
getty, networkd and resolved. The compressed archive is 441,237,402 bytes, pinned
by SHA-256 in [evidence.json](evidence.json). Native XNU full-init, interactive
input, online package installation and target installation gates remain false.

## Physical installation

The planned installer uses Apple-supplied boot assets fetched locally for the
supported Mac model and build. The host-side setup prepares a dedicated APFS
System/Data group, stages matching Recovery and Preboot files, and registers
an RDXNU entry with Apple Startup Options. A separate case-sensitive APFS
volume holds the Arch root. Both share the existing APFS container.

The release installer needs an explicit owner handoff in the test group's
paired One True Recovery. The `physical_recovery.sh` helper defaults to a
read-only check and verifies the model, boot environment build, APFS volumes,
kernel file digest, recovery mode, and pairing before its `configure` action
hands the collection to `kmutil`. It expects a release-specific
`recovery-target.plist`, the kernel collection, and the native `sha256` helper
in the same directory. Owner authorization happens locally in Recovery.

The guided path packages `finish_physical_launcher.sh` and
`finish_physical_install.sh` as **Finish RDXNU Installation**, launched from
Startup Options using the installer media marker. The launcher checks pairing
before prompting the owner, scopes the custom-kernel policy to the test group,
and restores the ordinary startup entry after `kmutil` records the collection.
Before changing the policy, it detects the board from the hardware device
tree, locates the target container's Preboot volume, and copies the board's
global restore ticket to the root of that group's `Restore` directory if
needed. It requires the existing board-specific personalized ticket and
preserves it. A missing global ticket previously produced `BYErrorDomain
Code=504` despite a valid Recovery pairing. The launcher checks that the
test group is in Permissive Security before invoking `kmutil`.

After first boot, the live recovery environment should offer console access,
network diagnostics, and installation using Arch's signed packages. Record the
installed root's UUID and verify it again before using it as a boot or reinstall
target. Normal package updates use pacman. Kernel and firmware updates follow
the matched-build policy and retain the last known working boot entry until the
replacement has booted. An eventual graphical installer can drive these same
setup and recovery operations.

On Mac14,5, the owner reached paired One True Recovery after selecting
`RDXNU-Test` as the default startup disk and choosing **Options** from a
power-button cold start. The installed custom boot object referenced by
LocalPolicy was unpacked and matched the staged XNU collection byte for byte.
The first custom boot stalled at the Apple logo. Native kernel execution and
the live-to-installed Arch round trip remain open release gates. Apple disk
identifiers can change in Recovery. Use the volume-group UUID for verification.

### Check RDXNU-Test Recovery pairing

On the development Mac, select the registered `RDXNU-Test` entry as the
temporary startup disk using the Recovery-only setup prompt. Once it confirms
the selection, shut down fully. Hold the power button until Startup Options
appears and choose **Options → Continue**. In **Utilities → Terminal**, run:

```sh
bputil -d -v "$RDXNU_VOLUME_GROUP_UUID"
```

Set `RDXNU_VOLUME_GROUP_UUID` to the UUID printed by the setup prompt. This
read-only check runs without mounting the test Data volume. The result must show **One True
Recovery** and **Paired** before authorizing the custom kernel. If either is
missing, keep the output for diagnosis and return to **Macintosh HD**.

If an authorized T6020 collection stalls at the Apple logo, build a separate
entry diagnostic with `make_physical_entry_checkpoint.py`. It redirects the
original entry to a framebuffer marker and intentionally stops. A red tile
in the upper-left corner confirms that iBoot passed control to the collection.
An unchanged logo leaves the result inconclusive. Retain the original
collection so it can be reauthorized from Recovery after the test.

## Installer root

`prepare.py` captures an independently pinned, complete package root, including
the pacman local database, Bash, systemd and arch-install-scripts. It retains the
original package binaries and normal systemd unit definitions. The installer
profile makes `rdxnu-installer.target` the default target and requires the normal
`multi-user.target`, networking daemons and an installer readiness service. The
console getty uses local root autologin for this installer profile. No SSH server
or remotely accessible login is enabled by these changes.

The readiness service requires real PID 1 systemd and active sysinit, basic,
multi-user, console-getty, networkd and resolved services. It checks the package
database, executes Bash and the pacstrap help path, and rejects failed units.
Starting network services alone does not prove DHCP, DNS, HTTPS or package
installation. Interactive console input and disk installation have separate gates.

The root archive preserves numeric ownership, modes, symlinks, ACL/xattr tar
metadata and the package database. Runtime mounts and Docker's injected host
configuration are excluded; empty mountpoints and deterministic hostname/hosts/
resolver configuration are added explicitly. Host home directories, package
cache and runtime logs are excluded. Required file hashes are checked in the
archive against the profile inputs; the capture rejects source changes.

Create the disposable updated container, then capture it:

```sh
docker run --name rdxnu-installer-build-20261127 --network bridge \
  sha256:0151e70bd01e7e4c891e903edf1dacba81656f04c6150bfce78d5a570e4df443 \
  sh -c 'pacman --disable-sandbox -Syu --needed --noconfirm arch-install-scripts'
python3 experiments/xnu-linux-abi/installer/prepare.py \
  --updated-container rdxnu-installer-build-20261127
python3 experiments/xnu-linux-abi/installer/reference.py
```

The pacman sandbox option is confined to the disposable Linux package-build
container, whose current runtime cannot apply pacman's Landlock sandbox.
Package signature checks stay enabled. A full package upgrade avoids a partial
rolling-release upgrade. Existing XNU regression package pins are unchanged.
The new installer image, package inventory and archive are separately hashed in
ignored `out/installer/`. Do not copy an archive into the VM as a bootable image
until the native init/runtime gates pass.

## Boot gates

| Gate | Required evidence |
| --- | --- |
| Complete root | Package database, original executable/library hashes, modes/ownership and installer tools captured in a root archive. |
| Linux reference | Real Linux PID 1 boots the full installer target, required services are active, no failed units, package set unchanged. Container conditions remain visible. |
| Native init lifecycle | XNU owns a Linux init domain with coherent IDs, child waiting, orphan adoption, signals and init-death teardown. See [LINUX-INIT.md](../LINUX-INIT.md). |
| Native runtime root | Actual root/cwd/fd resolution plus truthful proc, runtime, device and required cgroup/mount interfaces. No boot-marker workaround. |
| Native full unit boot | Unchanged systemd reaches the installer target with every required unit active; diagnostics preserve failures and skipped conditions. |
| Interactive installer | Real console input/output, job control, package verification, networking/DNS/HTTPS and pacman transactions. |
| Installation round trip | Install to an explicitly selected disposable target, verify its package database, then reboot into that installed root and reach its target. |

The Linux reference imports the actual hashed root archive into a fresh image
and boots that artifact. It runs the complete normal target graph, rather than replacing
it with the earlier `DefaultDependencies=no` one-service proof. It adds an exit
supervisor only to a separate reference image. That supervisor waits until the
installer target is active, captures all unit states and exits the container.
Those exit actions are absent from the installer archive.

No Linux reference result promotes the native XNU, console-input, networking or
installation gates. Root files are managed on writable storage; the separate
XNU/Apple boot environment remains governed by [UPDATE-POLICY.md](../UPDATE-POLICY.md).


## Disposable VM APFS root

`vm_volume.py` verifies the development VM, its VirtIO Data device and the pinned
Data/container UUID pair before preparing storage. `--create` creates a native
case-sensitive APFS volume in that same container; it does not repartition the
VM disk. The recorded volume UUID must be mounted at `/Library/RDXNU/arch-root`,
with ownership enabled. Default operation verifies only; `--mount` explicitly
mounts the recorded volume at that path. An absent/wrong volume is an error,
including when only the underlying Data directory exists. Native case-distinct
inode checks and an unmounted-target rejection have passed in the disposable VM.
These tools are fixture-specific and reject a physical Mac.

`prepare_vm_root.py` extracts the pinned installer archive only onto that verified
volume. It validates the shared archive digest in the VM, checks the required
file hashes and numeric owners/modes, and checks the 172-package database. Its
intent record rejects an unreviewed partial deployment. `diagnose_vm_root.py`
adds only the separately hashed diagnostic launcher and runs original systemd
with a bounded native supervisor. It records entry, exit and mount cleanup
separately from unit-boot success. The three tools share a process lock.

```sh
python3 experiments/xnu-linux-abi/installer/vm_volume.py --create
# After a VM reboot, explicitly restore the recorded mount if necessary:
python3 experiments/xnu-linux-abi/installer/vm_volume.py --mount
python3 experiments/xnu-linux-abi/installer/prepare_vm_root.py
python3 experiments/xnu-linux-abi/installer/diagnose_vm_root.py
```

Deployment on native APFS is not an installer-boot or installation-round-trip
pass. Device filesystems, cgroups, mount isolation, the full unit graph, console
input and networking still require their native qualification. Ordinary Arch
updates remain pacman package transactions; this archive supplies the live and
recovery/reinstallation environment.


## Boot the installed volume in the VM

The VM launcher can start an installed root on the separate case-sensitive
APFS volume `RDXNUArchSystem`. It uses `out/installer/vm-system-volume.json` to
verify the recorded UUID, APFS container, mountpoint, and ownership. The
installed root must be configured before it can be selected.

```sh
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
python3 experiments/xnu-linux-abi/installer/vm_volume.py --system --mount
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start --systemd --installed
```

The installed root uses its own systemd default target. To open the recovery
root, stop the console and restart it without `--installed`. Both commands
require the verified disposable VM.

### Run a service check without the display

Once the candidate kernel is running and the trial APFS root is mounted,
run a Linux shell fixture directly through systemd in the same VM. Stop the
interactive console first so the diagnostic owns the trial root. Set
`kernel_uuid` to the UUID of the running candidate.

```sh
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
python3 experiments/xnu-linux-abi/installer/qualify_systemd_vm.py \
  --kernel "$kernel_uuid" --mount-namespaces ./check-service.sh
```

Give the fixture a Linux shebang and have it return its check's exit status.
The launcher saves console output, fixture output, and mount diagnostics
under `out/checkpoints/<kernel-uuid>/`. Omit `--mount-namespaces` when the
fixture uses the default mount configuration. The diagnostic uses systemd's
kernel-command-line target for the fixture. Use the separate installed-volume
boot to qualify the normal target and interactive console.

## Install from VM recovery onto a fresh volume

Prepare a fresh trial volume in the same APFS container and start the recovery
shell. Any previously recorded system remains available for boot selection.

```sh
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
python3 experiments/xnu-linux-abi/installer/vm_install_trial.py prepare
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start --systemd
```

Run `bash /root/rdxnu-install-trial` in the Arch console. The script checks the
mounted target, runs stock `pacstrap`, and configures a local console for this
disposable VM. After it reports `RDXNU_DIRECT_PACSTRAP_PASS`, confirm the result
and start the new system.

```sh
python3 experiments/xnu-linux-abi/installer/vm_install_trial.py finish
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
python3 experiments/xnu-linux-abi/installer/vm_volume.py --system --trial --mount
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start --systemd --installed --trial
```

To return to the previous system, stop the console, then repeat the volume
mount and console start without `--trial`.

## Console and update verification

The core device/PTY backend is now implemented and natively exercised by the
mounts profile. For the separate original Arch Bash PTY and native display/HID
session, see [../terminal/README.md](../terminal/README.md). Run the scripted
`diagnose_vm_tty.py` gate before starting the live console. The diagnostic tools
reject a running live console so that a second test cannot tear down its mounts.
Full systemd/installer boot, cgroup2, networking and complete job control remain
separate qualification gates.

`qualify_update.py --refresh` starts a disposable Arch container from the
selected archive, performs a full package upgrade, writes a separate candidate
manifest, and runs the real Linux installer-init checks. Use
`--updated-container <name>` to qualify an existing stopped package-upgrade
container. Its report records package changes and preserves the selected
manifest. Native installer qualification remains a separate step.

`../audit_xnu_update.py <xnu-tag> --profile-build <build-result.json>` fetches
an official XNU release tag into a temporary checkout and checks whether the
entry and personality overlays still compose. The report records source and
overlay hashes and checks that the checkout stayed clean. Compilation, boot and
qualification still use the explicitly pinned source baseline.
