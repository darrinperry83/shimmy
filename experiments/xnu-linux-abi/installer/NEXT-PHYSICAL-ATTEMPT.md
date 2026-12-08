# Next physical Arch attempt — Mac14,5, build 25F80

The isolated T6020 kernel, native init, and 172-package Arch root passed their
static checks. The current v3 Recovery payload verifies against its receipt;
the Data-root `go` and guarded `install` commands verify their pinned hashes.
All 13 staged dyld cache files on the test System have `SF_RESTRICTED`, and
the test System is mounted read-only. The last guarded `install` reported a
configured Arch boot object, but the resulting LocalPolicy has not yet been
re-read with administrator access. **Arch has not booted on the physical Mac.**

## Latest Apple-logo stall — reported 7 December 2026

In paired One True Recovery, the v3 `go` check passed twice at 22:56 Sydney
time on 6 December: `pairing=yes`, `sip_fs_bit_0x2=no`,
`staged_inspect=pass`, `cache_restricted=yes`, and `access_gate=yes`. The owner
ran guarded `install`, typed `ARCH`, and saw `RDXNU_INSTALL configured=1`.
The test group's LocalPolicy then selected custom Image4 hash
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

## Verbose boot result — 7 December 2026

The owner booted RDXNU-Test with temporary `-v` in global NVRAM. Main macOS
showed verbose text; RDXNU-Test again showed only the static Apple logo, with
no progress bar or text. The photo is consistent with the earlier stall. No
new RDXNU boot-status file or relevant kernel panic report appeared. The
available post-boot logs do not identify whether iBoot entered the custom
kernel. The test group's boot-argument filter could have suppressed `-v`.
After returning to Macintosh HD, the guarded tool restored the original
NVRAM value and removed its private receipt; `-v` is no longer enabled.

## Console and root markers — attempted 8 December 2026

A separate T6020 console/root diagnostic collection has been built and
independently verified offline. Its hash-pinned payload and root-owned `diag2`
Recovery command were staged and verified on RDXNU-Test Data on 7 December.
The test Data root was secured from `dperry:staff 775` to `root:wheel 755` so
a normal user process cannot replace the command. The current Arch custom
boot object and startup selection were not changed by staging. The first
staged `diag` remains untouched. `diag2` could mount the exact test System
read-only and Preboot if Recovery left them unmounted; its current policy pin
is stale, so neither command is a next-step instruction.

In paired One True Recovery, the owner ran `diag2`, typed `DIAG`, and saw
`RDXNU_DIAG configured=1` for diagnostic kernel UUID
`10E3C5F1-7E0C-30BC-92B1-A4C1DD664CB6`. The test Preboot object with
custom hash
`491EE4B7B227268C82CF655E61ED5A16BC6285F169671BD69EA06B8225544DFF06B75B662E79CE857E95BC17A5965B2F`
was created at 12:08 AEDT. The owner booted it once and saw only the static
Apple logo, without visible C1, M1, or M2 text. That absence does not prove
XNU never entered: the C1 print can be buffered until video-console attachment,
and all three markers still depend on working display output. On the pinned
source, video-console attachment normally precedes the first root-mount
attempt, so a root-mount retry alone is an incomplete explanation for the
unchanged logo.

The owner then ran the guarded `install` command to restore the Arch candidate
and saw `RDXNU_INSTALL configured=1`. Its new Preboot object with hash
`F3031160128DFBACE7C3833099853284133AF16912034C2F139983CF8FE8E7B0D61D13DB539090F8383F21D932333523`
was created at 12:09 AEDT. Read-only `kmutil inspect` parses both installed
objects and confirms their embedded kernel UUIDs and 357 fileset entries
match the respective source collections. The currently selected test-group
LocalPolicy hash has not been re-read with administrator access since the
restore; the photos and object times establish command order, not a physical
Arch boot.

No fresh `/.rdxnu-boot-status` or relevant kernel panic report appeared. The
13:00 ResetCounter report records one boot failure and `wdog,reset_in1`, but
its `Boot stage: 0x0` is not a published kernel-entry indicator. It cannot
locate the stall in firmware or XNU. The old `diag2` pins the
6 December Arch hash and should not be rerun after this reinstall. The
offline white-tile entry probe is also not suitable for a physical trial:
it writes a framebuffer address before XNU's mapping is verified and could
fault before exception handling. The next boot change needs a safer observable
stage or a targeted boot-path correction.

A read-only startup check initially reported **RMatrixOS** selected. The
guarded selector then changed only the startup selection, and a fresh
read-only check confirmed **RDXNU-Test** (`/dev/disk4s8`) selected at 13:30
AEDT on 8 December. This prepares entry into the test group's Recovery; it
does not prove a new Recovery session is paired. Disk numbers can change.

## Completed custom-object handoff test

A payload-free, non-release m1n1 control has been built offline from pinned
Asahi source for this Mac. Its raw arm64 image has a verified entry at `0x800`,
uses the framebuffer console, and falls into USB proxy mode when there is no
appended payload. The local [offline verifier](../physical_handoff/verify_m1n1_control.py)
checks its source commit, SHA-256, entry, build settings, and absence of an
appended payload. The binary lives in ignored local build output, so a fresh
clone must fetch and rebuild that pinned source before staging. The test uses
the existing RDXNU-Test OS group; it does not require another macOS
installation or run Arch.

On 8 December, the guarded [Stage Handoff Control.command](Stage%20Handoff%20Control.command)
staged the verified binary and short `handoff` command on the protected
RDXNU-Test Data volume. Its post-stage check reported both payload and command
`verified`, and confirmed the current test-group `coih` is the restored Arch
object `F3031160...2333523`. Staging changed neither boot policy nor startup
selection. Do not rerun it for this trial. Its exact local source and policy
pins make this a **machine-specific diagnostic**, not a general Mac installer.

RDXNU-Test was selected for paired Recovery. In that paired One True Recovery,
the owner ran the staged short command:

```sh
sh /Volumes/RDXNU*Data/handoff
```

The command checked the exact machine, volumes, build, current Arch policy,
restore tickets, pairing, and payload hashes. The owner typed `HANDOFF`;
`kmutil` reported `installing boot object... done`. The post-configuration
policy read passed its pairing and Permissive checks and yielded a changed
96-digit `coih`, but the script then printed `RDXNU_HANDOFF_FAIL New Preboot
object missing`. Its final check searched for a bare hash filename. Apple
actually placed the object at `kernelcache.custom.<hash>` in the active test
Preboot cache directory. Read-only inspection found the new
`kernelcache.custom.44D07B8F...F6AFF16E` there, root-owned, 5,049,039 bytes,
created at 15:32 AEDT. Its embedded 5,046,272-byte raw image exactly matches
the pinned m1n1 SHA-256
`b1d9a434da1ef5b3dddeac4e926d9dcf3d471d5236398fff33aa421b87c7c822`.
After the physical test, a privileged read-only `bputil` check confirmed the
selected `coih` exactly equals that new object's hash. This was a **specific
false-negative post-check**, not a general
license to ignore a `RDXNU_HANDOFF_FAIL`. The source check has been corrected;
the already staged command still has the old check and should not be rerun.

The owner selected **RDXNU-Test** for one physical boot. The screen showed
m1n1 initialization, `No valid payload found`, and **`Running proxy`** with
its framebuffer display. The owner then returned to Macintosh HD through
Startup Options. No second computer or USB connection was needed to observe
this result. This is a physical custom-object handoff proof, not an XNU or
Arch boot. A subsequent read-only `bless --getBoot` still selected RDXNU-Test,
so an ordinary restart may return to m1n1; Macintosh HD remains available
through Startup Options.

RDXNU-Test currently selects this m1n1 control. The successful display and
policy read show that this test group can hand off a raw custom object and
display its output. They do not distinguish iBoot rejecting an XNU
fileset from XNU starting and stalling before observable console output.
The next controlled trial needs a stock-KC or earlier XNU-specific control;
do not repeat the m1n1 trial or the stale `diag2`. The existing guarded
`install` command can restore the Arch candidate from paired Recovery when
needed, but that candidate remains stalled at the Apple logo.

## Next controlled XNU test — exact stock 25F80 collection

The next test uses the exact 25F80 stock boot KC extracted from the currently
running Macintosh HD Preboot entry, rather than the experimental Arch kernel.
Its embedded kernel UUID `24CFFB64-4032-38AF-AD6A-48C74B5137BD` matches
the running macOS `kern.uuid`; its SHA-256 is
`ae3f7e0a11ec1f0f4b70b5a4bb893634783d5ed05bf1ff43e0be64ae7599a244`.
`kmutil inspect` accepts its 357 fileset entries. This establishes an exact
stock input for the test; it does **not** establish that it can boot from the
minimal RDXNU-Test System.

The [guarded stock stager](stage_stock_kdk_control.py) and
[Finder launcher](Stage%20Stock%20XNU%20Control.command) publish only that
hash-pinned KC and a short `stock` command to RDXNU-Test Data. They do not
change boot policy or startup selection. The generated command requires the
current m1n1 `coih`, paired One True Recovery, the exact Mac/build/volumes,
a read-only test System, restore tickets, and matching payload hashes. It
checks the changed test-group policy and `kernelcache.custom.<hash>` object
after configuration. The local [panic baseline](../physical_handoff/record_xnu_control_evidence.py)
recorded zero reports before this test.

On 8 December the administrative staging copy reported both the payload and
`stock` command `verified`. An independent read found the KC and command
root-owned with the pinned SHA-256 values; `bless --getBoot` still selected
RDXNU-Test, and boot policy was not changed by staging.

Enter the Recovery paired to RDXNU-Test through Startup Options. In Recovery
Terminal, with **RDXNU-Test Data mounted**, run:

```sh
sh /Volumes/RDXNU*Data/stock
```

Type `BOOT` only if the checks pass. The Mac owner may need to authenticate
for `kmutil`. A successful configuration prints `RDXNU_STOCK configured=1`
with a new policy hash; it is **not** a boot result. The read-only
[configured-object verifier](../physical_handoff/verify_configured_stock_control.py)
can then decode the selected Preboot object in macOS and compare its embedded
KC to the pinned stock SHA-256. Select RDXNU-Test for one boot, photograph the
screen, then return to Macintosh HD through Startup
Options. After that return, run the read-only evidence collector's `--after`
mode in macOS and inspect any new panic report. A fresh `Process 1 exec of
/sbin/launchd failed` panic would prove this stock XNU reached root mount and
userspace startup. The test System has no `/sbin/launchd`, so a normal macOS
desktop is not expected. A static Apple logo or no panic report leaves the
point of failure unresolved. Do not infer XNU entry merely from the custom
policy hash or `kmutil` success.

The separately built [source XNU control](../physical_handoff/README.md)
uses stock startup and stock driver IDs, but still includes reconstructed SEP
support. It remains offline pending the stock result. The existing guarded
`install` can restore the unproven Arch candidate from paired Recovery if a
later test needs it; the stale `handoff` and `diag2` commands must not be run.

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
read-only. The last guarded `install` configured the current candidate, so
repeating the old pairing or configure sequence will not diagnose this stall.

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

The completed verbose diagnostic does not need another Recovery visit. If a
future change does, `Security Mode: 1` describes the test group's policy; it
does **not** show that a new Recovery session is paired to it. An earlier
read-only `bless --getBoot` check identified RDXNU-Test (`/dev/disk4s8`) as
the selected startup installation at that time. A newer check instead
identified RMatrixOS (`/dev/disk3s2`); these disk numbers can change. Choose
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
It does not reboot. The owner saw `RDXNU_INSTALL configured=1` on both the
6 December attempt and the 8 December restoration. A policy read verified the
6 December object; the 8 December policy still needs a privileged read.
**Do not rerun `go` or `install` merely to repeat the completed diagnostics.**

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
