# Next physical Arch attempt — Mac14,5, build 25F80

The isolated T6020 kernel, native init, and 172-package Arch root passed their
static checks. The current v3 Recovery payload verifies against its receipt;
the Data-root `go` and guarded `install` commands verify their pinned hashes.
All 13 staged dyld cache files on the test System have `SF_RESTRICTED`, and
the test System is mounted read-only. The current custom kernel is authorized
in the RDXNU-Test policy, but **Arch has not booted on the physical Mac.**

## Latest Apple-logo stall — reported 7 December 2026

In paired One True Recovery, the v3 `go` check passed twice at 22:56 Sydney
time on 6 December: `pairing=yes`, `sip_fs_bit_0x2=no`,
`staged_inspect=pass`, `cache_restricted=yes`, and `access_gate=yes`. The owner
ran guarded `install`, typed `ARCH`, and saw `RDXNU_INSTALL configured=1`.
The test group's LocalPolicy now selects custom Image4 hash
`50C3100AD568E3FF43EF5372F065265D867B3D67E23BFB20FF8EED6311518D5BE86FADF8399D82773DAE69D553BB6F28`.
A new object with that hash appeared in the active test Preboot directory at
22:57. The older 1 December object remains there but is not selected by this
policy.

Selecting RDXNU-Test then showed only a static Apple logo, with no progress
bar, text, or restart. The collector found no fresh Arch `/.rdxnu-boot-status`
and no new panic report. This is a **post-configuration physical boot stall**;
neither the screen nor the missing files establish whether iBoot entered the
custom kernel or where it stopped.

The test System is unsealed and has no APFS snapshot, and its policy still has
Signed System Volume verification enabled (`sip1: absent`). This is a possible
XNU root-mount or root-authentication problem: the pinned XNU can retry a
failed root mount indefinitely and checks `FSIOC_KERNEL_ROOTAUTH` after a
successful mount. It is **not proof of an iBoot seal failure**. The
[Asahi installer](https://github.com/AsahiLinux/asahi-installer/blob/main/src/step2/step2.sh)
can enter a raw, unsealed APFS System volume without a snapshot or `sip1`
disabled. [Apple's LocalPolicy reference](https://support.apple.com/en-ca/guide/security/secc745a0845/web)
explains the `sip1` setting. Do not change it or create a snapshot based on
this clue alone.

## Next controlled diagnostic: verbose boot

Verbose boot is already enabled for this attempt: NVRAM ends in `-v`, and the
original value is saved in a root-owned, mode-0600 private receipt. **Do not
run `--enable` again.** From the repository root in primary macOS, verify the
plan with administrator access:

```sh
sudo python3 experiments/xnu-linux-abi/installer/verbose_boot_args.py
```

The root plan should say `enabled-by-this-tool`; a non-root read reports
`receipt-requires-root` because it cannot read the private receipt. No new
Recovery `go` or `install` run is needed; the current custom object is already
selected. Boot RDXNU-Test once and photograph any text, panic, progress bar,
or change from the static logo. `-v` may be filtered by the test group's boot
policy, so another static logo remains inconclusive.

After returning to Macintosh HD through Startup Options, double-click
[Restore Verbose Boot.command](Restore%20Verbose%20Boot.command) in Finder,
enter the administrator password in Terminal, and wait for its verified
success message. The equivalent Terminal command is:

```sh
sudo python3 experiments/xnu-linux-abi/installer/verbose_boot_args.py --restore
```

The restore action refuses to overwrite a value changed by another process.

## If verbose boot still shows only the logo

The separate console/root diagnostic collection has been built and verified
offline. It is **not staged or configured**. A still-static logo does not
prove that the kernel failed to start: the test policy may filter `-v`.
Send the screen photo before taking this next step so the result can guide
the diagnostic.

For a separate marker attempt, double-click
[Stage Console Diagnostic.command](Stage%20Console%20Diagnostic.command) in
primary macOS. It verifies the pinned diagnostic collection and repairs the
test Data folder from its recorded `dperry:staff 775` state to
`root:wheel 755`, then stages a root-owned `diag` command. That folder
protection prevents a normal user process from replacing the command after
publication. Staging leaves the current Arch boot object and startup choice
alone. It requires the local diagnostic build files under
`out/physical-handoff/console-root-diagnostic`.

In paired One True Recovery, with RDXNU-Test System, Data, and its Preboot
volume mounted, the exact command is:

```sh
sh '/Volumes/RDXNU-Test - Data/diag'
```

The command checks the machine, test volumes, existing Arch boot hash, pinned
files, restore tickets, pairing and cache access; it then asks for `DIAG` and
configures only the test System with a different diagnostic kernel. It does
not select a startup disk or reboot. Only then boot RDXNU-Test once and
photograph any `RDXNU DIAG C1`, `M1`, or `M2` line, panic, or unchanged logo.
Those markers tell us whether XNU reached its console or root mount path.
An absent marker remains inconclusive if video output never attaches.
After the trial, the already staged guarded `install` command can reselect
the Arch candidate in paired Recovery. Do not interpret the diagnostic
kernel as a successful Arch boot.

## Earlier Apple-logo stall — 6 December 2026

The generated `go` script displayed that Recovery was paired to RDXNU-Test.
The owner then selected RDXNU-Test as Startup Disk. It remained at the Apple
logo without a loading screen. `go` only inspects the staged files and policy:
it does **not** install or authorize the Arch candidate. The active test
Preboot boot object dates from 1 December;
the current Arch candidate was staged on 6 December. Selecting Startup Disk
therefore retried the existing configured boot object.

The read-only post-attempt collector found the exact test volumes, staged
payload, and 172-package Arch root still verified. It found no new
`/.rdxnu-boot-status` on the Arch root and no new panic report. Its result is
`pre_mount_outcome_unknown`: neither the Apple logo nor the missing status
file proves whether the custom kernel began executing. The previous custom
boot also stalled at the Apple logo.

The subsequent paired One True Recovery photo and the collector-verified
report at `.rdxnu-recovery-check.20261206T095334Z.347` agree: `OS Pairing
Status: Paired`, `Security Mode: Permissive ... 1`, and `SIP Status: Enabled
(sip0): absent`. The generated summary is `pairing=yes`,
`sip_fs_bit_0x2=no`, `staged_inspect=pass`, and `configure_not_run=1`. The
revised helper and exact test volumes passed inspection, but this check did
not authorize the Arch kernel. It recorded the v2 helper's SIP gate before
the restricted cache flags were applied.

The later v3 check and `install` resolved the uncertainty about boot
authorization: the current policy does select the new object. A framebuffer
entry checkpoint remains an offline diagnostic, not an installed Arch boot
candidate. Its older build targets a different kernel UUID and should not be
used for the next attempt.

Macintosh HD remains available through Startup Options for returning to the
ordinary macOS installation.

## Current boot gate

The prior cache copy lacked the `restricted` filesystem flag, so the v2 helper
required the test boot's `CSR_ALLOW_UNRESTRICTED_FS` bit (`sip0 & 0x2`). All
13 test-System cache files now have `SF_RESTRICTED`, and the current v3 `go`
and `install` checks passed with `sip_fs_bit_0x2=no`. The test System is
read-only. The installed custom object is the current candidate, so repeating
the old pairing or configure sequence will not diagnose this stall.

The immutable legacy and v2 payloads on test Data still match their receipts
but must not be configured for this attempt. The v3 helper is separately
staged, receipt-verified, and pinned by the Data-root commands. Its guarded
`install` action configured the current object without replacing the older
payload directories.

The older `finish_physical_install.sh` and `test-entry.sh` flows target earlier
boot experiments and are not the next Arch attempt.

The earlier Recovery photo's `cmp: command not found` came from a superseded
helper. Its following "root restore manifest ... missing or different" message
was caused by that failed comparison. The currently staged helper uses its
bundled SHA-256 tool instead. The test group's Preboot root restore manifest
exists and matches the staged source; its personalized ticket also exists.
There is no manifest to regenerate for the read-only check. The generated
`go` shortcut invokes `inspect`, which stops before restore-ticket handling.

The preboot evidence baseline at
`experiments/xnu-linux-abi/out/installer/physical-attempt-baseline.json` was
already captured. It records the exact test and Arch volume UUIDs, a
read-only test System, a verified Arch root and staged payload, no native boot
status file, and no recent panic reports. It is a local generated artifact and
is not committed to Git.

## If another Recovery change becomes necessary

The verbose diagnostic above does not need another Recovery visit. If a
future change does, `Security Mode: 1` describes the test group's policy; it
does **not** show that a new Recovery session is paired to it. An earlier
read-only `bless --getBoot` check identified RDXNU-Test (`/dev/disk4s8`) as
the selected startup installation; Macintosh HD is `/dev/disk4s1`. Choose
Macintosh HD in Startup Options to return to macOS. [Apple's paired recoveryOS guidance](https://support.apple.com/en-hk/guide/security/sec4cf9d63a6/web)
explains that holding power from shutdown loads Recovery paired with the
**selected startup installation**. The ordinary Macintosh HD Recovery and
fallback Recovery cannot authorize changes for this test group.

From primary macOS, open this repository's `installer` folder in Finder and
double-click [Select RDXNU Recovery.command](Select%20RDXNU%20Recovery.command).
It checks the exact System/Data group and the active RDXNU-Test Preboot entry,
then prompts the Mac owner before changing the temporary startup selection.
It does not reboot or modify LocalPolicy. The underlying Python selector's
default action is read-only; these are the equivalent Terminal commands if
needed for diagnosis:

```sh
python3 experiments/xnu-linux-abi/installer/select_paired_recovery.py
sudo python3 experiments/xnu-linux-abi/installer/select_paired_recovery.py --select
```

After it confirms RDXNU-Test is selected, **shut down fully**. From the off
state, press and hold the power button once until Startup Options appears;
choose **Options → Continue**. A normal Restart could try to boot the test
System instead of entering Recovery. If the selector cannot verify the target
or its Preboot entry, stop and use Macintosh HD. The test group was paired by
this selection route on an earlier attempt, but the new Recovery session must
verify pairing again. Selection alone does not prove pairing.

## Guarded Recovery check and installation — completed for this candidate

For a fresh staging on this Mac, double-click
[Stage RDXNU Recovery.command](Stage%20RDXNU%20Recovery.command) in Finder
and enter the administrator password in its Terminal window. It stages files
on test Data without configuring a boot object or restarting. This staging
already completed for the current candidate.

In the **RDXNU-Test group's paired One True Recovery**, mount only its
System and Data volumes. The test System UUID is
`E29F545F-30D6-4978-81A7-A3117E41FD9B`; the test group/Data UUID is
`ABE5A23B-AF88-4032-8A51-4EF19A07708E`. The historical v2 `go` cannot
authorize this restricted-cache path. The separate v3 payload, Data-root
`go`, and Data-root `install` are now staged and verified. For a new
configuration attempt, run this short command in Recovery Terminal:

```sh
sh /Volumes/RDXNU*Data/go
```

The v3 `go` shortcut verifies the mounted target and frozen payload, displays
the test group's pairing, security, and SIP policy, checks the restricted
cache flags, then runs the staged helper's read-only `inspect` action. It
never configures a kernel or changes policy.
It also saves a small report with the pairing, SIP-bit, restricted-cache, and
inspection results on test Data as `.rdxnu-recovery-check.*`. The post-attempt
collector can read it from primary macOS. The report is a diagnostic, not boot
authority.
If test Data appears under a different Recovery mount name, use its actual
`/Volumes/<name>/go` path instead. If it reports an identity mismatch, stop.

Require `RDXNU_CHECK pairing=yes`, `cache_restricted=yes access_gate=yes`,
and `staged_inspect=pass` in the v3 output. The historical v2 report only
recorded `pairing=yes`, `sip_fs_bit_0x2=no`, and `staged_inspect=pass`; it does
not qualify this new path. If any v3 result is missing or fails, stop. If all
pass, run the second short command in the **same paired Recovery session**:

```sh
sh /Volumes/RDXNU*Data/install
```

Type uppercase `ARCH` only when it requests confirmation. `install` independently
verifies the exact test volumes, pinned files and v3 `go`, reruns the check,
then invokes the pinned helper's `prepare-restore` and `configure` actions.
It does not reboot. The owner already saw `RDXNU_INSTALL configured=1` on
this attempt, and the subsequent read-only LocalPolicy check confirmed the
new object. **Do not rerun `go` or `install` for the verbose diagnostic.**

Stop and record the `OS Pairing Status`, `Security Mode`, and `SIP Status ...
(sip0)` lines. Require **One True recoveryOS** and **Paired** for RDXNU-Test
before interpreting its policy. Do not run the helper's `prepare-restore` or
`configure` directly as the inspection step; the guarded `install` performs
them only after its own checks and `ARCH` confirmation. Do not run `bputil -n`:
it recreates LocalPolicy and can clear `sip0`.

If `sip0` remains absent, v3 must verify `SF_RESTRICTED` on all 13 staged
cache files before it can accept the cache mapping gate. The v2 payload
remains a historical artifact. The guarded `install` repeats the v3 checks
before invoking the owner's restore-ticket and `kmutil configure-boot` path.

After a physical attempt, return to the ordinary Macintosh HD through
Startup Options if needed. From primary macOS, compare against the existing
baseline without `--baseline`:

```sh
python3 experiments/xnu-linux-abi/installer/collect_physical_attempt.py \
  --candidate experiments/xnu-linux-abi/out/boot-candidates/0186fe43b32e004a-boot-35e68f979e20
```

A fresh `/.rdxnu-boot-status` on the verified Arch root proves native init
reached that mounted volume; it does not prove systemd completed boot. A
missing or stale file leaves the pre-mount outcome unknown. The collector also
compares staged payload hashes and recent panic reports. The status value is
mode 0600 and requires an already authorized root shell to read; ordinary
users can still compare its owner, mode, and timestamp.

Interactive physical login remains a separate gate. The current native init
forwards systemd PTY output only. The [offline HID prototype](../physical_input/README.md)
passes synthetic keyboard-to-PTY tests but has not opened the HID server or
received a built-in keyboard event in physical boot.
