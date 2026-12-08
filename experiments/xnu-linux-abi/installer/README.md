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

The physical `RDXNU-Test` group began as a boot-policy and Recovery stub.
Its System volume now holds the staged native init, dyld runtime, APFS mount
helper, device and Arch mountpoint directories, and Arch handoff. The separate
case-sensitive `RDXNUArch` volume holds the verified Arch root. The physical
boot path has not yet executed, so the mount and Arch command remain unproven.
The isolated T6020 DEVELOPMENT collection selects `/sbin/rdxnu-init` first
and admits its Linux ELF/domain path without global boot arguments. A native
bootstrap prototype can resolve the pinned APFSX volume UUID, mount the
case-sensitive root, verify its original Arch Bash, systemd and interpreter,
run Bash `--version` as a bounded Linux-domain proof, and then attempt systemd
while native process 1 remains alive. The
physical root tools below prepare an exact-volume handoff. This path uses a
staged native runtime and still needs hardware services; it does not require
a full macOS installation. The 163-image dynamic library closure is staged,
mostly in 13 arm64e cache files. The native PTY supervisor does not yet relay physical keyboard
input, and original systemd full init remains unqualified. The collection and
prototype are offline artifacts, not a booted Arch system. The separate
`test-entry` checkpoint deliberately halts at kernel entry and is only a
handoff diagnostic. Its staged Recovery helper now refuses `configure` so the
default command cannot install that checkpoint again. The earlier custom T6020 collection
stalled at the Apple logo, so kernel execution, bootstrap, console and Linux
init remain distinct physical runtime gates.

`physical_volume.py` checks the recorded Mac, APFS container and test group
before its explicit root-only `--create` operation. It refuses an existing
unrecorded `RDXNUArch` volume. `prepare_physical_root.py` verifies the pinned
441 MB archive and, after that volume exists, uses explicit root-only
`--deploy` to extract and verify the Arch root. Both tools default to read-only
plans. A deployment writes a SHA-256-pinned handoff for
`/rdxnu/physical-root-handoff.conf`; staging that handoff on the boot System
volume is a separate step. `physical_runtime_plan.py` verifies the build-matched
dyld, `mount_apfs`, 13 arm64e cache files and signed bootstrap before reporting
their proposed System destinations. Its initial check found 16 missing native
files. The volume creation operation has
completed on this Mac: `RDXNUArch` is case-sensitive, ownership enabled, and
recorded as `D94CC427-2B57-46AF-8C8E-6B6A56C98DC6`. The pinned archive was
deployed there; 172 packages, 20 required files, and the SHA-256 handoff passed
verification. All 18 staged runtime assets and both receipts now verify, and
the test System is mounted read-only again.

`stage_physical_runtime.py` defaults to a read-only plan. Its explicit root-only
`--stage` requires the verified Arch handoff and the exact unsealed test System
volume already mounted writable. It records and normalizes only that volume's
required parent directories, creates empty `/dev` and Arch mountpoint directories,
copies the pinned runtime and handoff, and verifies matching receipts. A partial
transaction stops for inspection. `--stage-with-remount` handles the initial
read-only System mount; `--restore-read-only` can finish a verified stage left
writable by an interrupted remount. Both read-only restores use a fresh APFS
mount of the exact test System volume. `prepare_physical_boot.py --candidate BUNDLE`
then checks the exact kernel, bootstrap, runtime, Arch root, target identities,
and read-only System mount state. It currently passes for a controlled attempt.
Only a passing gate permits `stage_physical_recovery_payload.py --candidate
BUNDLE --stage` to publish a separate test-Data Recovery payload. These tools
prepare a controlled physical attempt; they do not establish that dyld loads,
Arch executes, the keyboard works, or systemd completes a boot.

The current candidate's legacy immutable payload is independently verified
under `RDXNU-Test - Data/rdxnu-arch-attempt-1316c8cd-a918-3136-bbd7-585213331127`.
The v2 and v3 helper revisions are staged in separate root-owned directories
keyed by their full helper SHA-256 values; the generated `go` and `install`
commands pin and verify v3. All 13 staged dyld cache files have
`SF_RESTRICTED`, and the test System is read-only. The current custom kernel
was last reported configured by `install`, but Arch has not booted on the
physical Mac. A privileged policy read is still needed after the 8 December
restoration.

The [current physical next steps](NEXT-PHYSICAL-ATTEMPT.md)
record two physical attempts. The earlier 6 December attempt ran `go` but
did not install the Arch candidate; selecting RDXNU-Test retried an older
custom object and stalled at the Apple logo. In the later attempt, two v3
Recovery reports confirmed `pairing=yes`, `cache_restricted=yes`,
`access_gate=yes`, and `staged_inspect=pass`. The owner ran `install`, typed
`ARCH`, and saw `RDXNU_INSTALL configured=1`. A new custom object appeared in
the active test Preboot directory, and the test group's then-current `coih`
exactly matched its `50C3100A...BB6F28` name. This second boot also stopped
at a static Apple logo with no progress bar or text. There is no fresh Arch
boot-status file or panic report, so kernel entry remains unproven.

RDXNU-Test has no sealed System snapshot and its LocalPolicy still has
`sip1: absent` (Signed System Volume verification enabled). That alone does
not prove an iBoot failure: the [Asahi installer](https://github.com/AsahiLinux/asahi-installer/blob/main/src/step2/step2.sh)
can enter an unsealed raw System volume without a snapshot. The pinned XNU
can also stall later:
`bsd_init` retries failed root mounts indefinitely and checks root
authentication after mounting. The verbose attempt comes before any change
to `sip1` or the test volume's snapshots.

The temporary verbose boot test showed text in primary macOS but only the
static Apple logo on RDXNU-Test. The guarded
[verbose_boot_args.py](verbose_boot_args.py) tool has restored the original
NVRAM value and removed the private receipt. This result does not locate the
test boot stall; the test policy may filter `-v`, and no fresh status file or
panic report appeared.

A separate console/root marker collection is built and independently
verified. [Stage Console Diagnostic.command](Stage%20Console%20Diagnostic.command)
has secured the test Data folder and staged the exact diagnostic payload.
The improved `diag2` Recovery command was verified there; it mounts only
the recorded test System and Preboot when needed, and requires typed `DIAG`
before configuring the test System. On 8 December, the owner configured and
booted that diagnostic kernel, but the screen remained at a static Apple
logo with no visible text. The owner then ran guarded `install` to restore
the Arch candidate. The diagnostic result does not locate the stall because
visible markers depend on video-console attachment and display output. The
staged `diag2` is now pinned to an older Arch policy hash; do not rerun it.
See [the current physical next
steps](NEXT-PHYSICAL-ATTEMPT.md) and the
[diagnostic handoff](../physical_handoff/README.md).

A pinned, payload-free m1n1 control is now built and offline-verified for this
Mac. [Stage Handoff Control.command](Stage%20Handoff%20Control.command) copied
it and a guarded `handoff` Recovery command to test Data on 8 December without
changing boot policy or startup selection. Both staged files verified, and a
policy read confirmed the restored Arch `coih`. In paired Recovery the owner
typed `HANDOFF`, and `kmutil` reported the raw object installed. The final
check mistakenly searched for a bare hash filename and reported failure;
read-only inspection found the new `kernelcache.custom.<hash>` with an embedded
raw image matching the pinned m1n1 binary exactly. The source check is fixed.
The owner then booted RDXNU-Test and photographed m1n1's visible `Running
proxy` screen, proving custom-object handoff on this test group. A read-only
policy check confirmed the selected hash matches that object. This does not
prove the custom XNU collection starts; see [the next physical
steps](NEXT-PHYSICAL-ATTEMPT.md).

For a new installation attempt on this Mac, the Finder launcher
[Stage RDXNU Recovery.command](Stage%20RDXNU%20Recovery.command) stages the
v3 payload and short Recovery commands. In the test group's paired One True
Recovery, the read-only diagnostic is:

```sh
sh /Volumes/RDXNU*Data/go
```

It verifies exact volumes and pinned payload, pairing, restricted cache
flags, and the staged helper's read-only inspection. Require
`RDXNU_CHECK pairing=yes`, `cache_restricted=yes access_gate=yes`, and
`staged_inspect=pass` before running the guarded configuration in that same
paired Recovery session:

```sh
sh /Volumes/RDXNU*Data/install
```

Type `ARCH` at its confirmation prompt. The guarded installer independently
verifies its pins, reruns `go`, then calls the pinned helper's
`prepare-restore` and `configure` actions. It does not reboot. This workflow
already completed for the current candidate.

The historical v2 photo and saved Recovery report confirm **One True
recoveryOS, Paired**, **Permissive Security Mode 1**, and `SIP Status: Enabled
(sip0): absent`. The check reported `pairing=yes`, `sip_fs_bit_0x2=no`,
`staged_inspect=pass`, and `configure_not_run=1`. The collector verified the
report and v2 payload. Those results preceded the cache flag repair. Pinned
XNU needs either `SF_RESTRICTED` cache files or the test group's
`CSR_ALLOW_UNRESTRICTED_FS` bit (`sip0 & 0x2`) to pass this mapping gate.
All 13 test-System caches now have the flag; v3 verified them in paired
Recovery. The test System is read-only.
Permissive Security alone does not establish the independent SIP setting, and
`bputil -n` recreates the test group's policy.

The legacy Data-volume copy of `physical_recovery.sh` predates this SIP check.
Do not run its `configure` action. Its frozen receipt still verifies and was
not replaced. `stage_physical_recovery_payload.py --stage-revision` created a
separate, receipt-verified v2 payload. V2 still fails closed on a missing SIP
bit; a separate v3 payload now verifies the restricted-cache alternative and
was used for `kmutil`. The second RDXNU-Test attempt did not reach observable
Arch userspace.

The exclusive preboot baseline is already saved under
`out/installer/physical-attempt-baseline.json`. After an actual attempt and
return to primary macOS, run the collector without `--baseline` to
compare the exact mounted volume identities, staged payload hashes, Arch root
status file, test-group display policy when readable, and recent panic reports.
The collector never mounts or modifies a volume or boot policy and never asks
for administrator access. `bputil -d` requires root, so an ordinary run records
that policy display as unavailable. Native init writes the status file mode
0600, so an ordinary run can still compare its verified owner, mode and
timestamp, but needs an already authorized root shell to read its milestone
value. A fresh unreadable file is reported as
`fresh_arch_root_status_metadata_observed` without claiming which milestone it
contains. A missing or unchanged file is reported as
`pre_mount_outcome_unknown`: native init writes it only after the Arch APFS
root has mounted, so its absence does not show whether the kernel received
control.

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
The macOS staging step records the hardware board from the verified kernel
bundle. Before changing the policy, Recovery checks the Mac model, checks
`hw.targettype` when present, locates the target Preboot volume, and copies the board's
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

For this physical attempt, use the [paired Recovery selection and short check
steps](NEXT-PHYSICAL-ATTEMPT.md). The Finder launcher selects the verified
RDXNU-Test entry only after owner authentication. Shut down fully, hold power
from the off state, and choose **Options → Continue**. Mount RDXNU-Test System
and Data, then run `sh /Volumes/RDXNU*Data/go` in **Utilities → Terminal**.
The read-only output must show **One True Recovery** and **Paired** for the test
group before any custom kernel authorization. If either is missing, keep the
output for diagnosis and return to **Macintosh HD**.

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
python3 experiments/xnu-linux-abi/installer/vm_volume.py --mount
python3 experiments/xnu-linux-abi/installer/vm_install_trial.py --trial-slot netboot prepare
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start --systemd --network-interface en0
```

Run `bash /root/rdxnu-install-trial netboot` in the Arch console. The script checks the
mounted target, runs stock `pacstrap`, and configures a local console for this
disposable VM. After it reports `RDXNU_DIRECT_PACSTRAP_PASS`, confirm the result
and start the new system.

```sh
python3 experiments/xnu-linux-abi/installer/vm_install_trial.py --trial-slot netboot finish
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
python3 experiments/xnu-linux-abi/installer/vm_volume.py --system --trial-slot netboot --mount
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start --systemd --installed --trial-slot netboot --network-interface en0
```

To return to the previous system, stop the console, then repeat the volume
mount and console start without the trial selection. Use a new name for each
fresh install. Omitting the slot on `vm_install_trial.py` uses the original
unnamed trial volume, selectable with `--trial`.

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
