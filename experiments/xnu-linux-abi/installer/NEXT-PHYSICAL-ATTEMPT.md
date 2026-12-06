# Next physical Arch attempt — Mac14,5, build 25F80

The isolated T6020 kernel, native init, and 172-package Arch root passed their
static checks. The frozen legacy Recovery payload and the staged v2 helper
revision verify against their own receipts; `go` currently pins v2. All 13
staged dyld cache files on the test System now have `SF_RESTRICTED`, and the
test System is mounted read-only. **Arch has not booted on the physical Mac.**
The v3 helper that accepts this restricted-cache alternative still needs to
be staged and verified before any new boot authorization. The combined
staging action also generates a guarded Data-root `install` command; its
administrator-authorized publication is pending as of this note.

## Latest Apple-logo stall — 6 December 2026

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

**Do not select RDXNU-Test for another boot yet.** The current Arch candidate
needs a receipt-verified v3 Recovery payload and a paired Recovery check of
its restricted-cache gate. The guarded `install` command then requires an
interactive `ARCH` confirmation before it prepares the restore ticket and
configures the boot object. It does not reboot. The test group's `sip0` bit
`0x2` remains absent; v3 is designed to accept verified `SF_RESTRICTED`
cache flags instead. If the next correctly configured attempt remains
inconclusive, a separate framebuffer entry checkpoint can test whether iBoot
transferred control to the collection; it intentionally halts and is not an
Arch boot.

Macintosh HD remains available through Startup Options for returning to the
ordinary macOS installation.

## Current hold

The prior cache copy lacked the `restricted` filesystem flag, so the v2 helper
required the test boot's `CSR_ALLOW_UNRESTRICTED_FS` bit (`sip0 & 0x2`). The
paired Recovery display showed Permissive Security with `sip0: absent`, and
the saved v2 report confirms `sip_fs_bit_0x2=no`. All 13 test-System cache
files have since been given `SF_RESTRICTED`; the test System is read-only
again. A v3 helper must verify those flags in paired Recovery before accepting
this path with the SIP bit still absent.

The immutable legacy payload on RDXNU-Test Data contains an older
`physical_recovery.sh` without the new `sip0` guard. Its files still match its
own receipt, but that legacy payload must not be configured as the next step.
`stage_physical_recovery_payload.py --stage-revision` staged the v2 helper in
a separate root-owned, receipt-verified directory. V2 still fails closed on
missing `sip0` bit `0x2`. The forthcoming v3 helper must be staged as another
verified revision; neither prior payload should be replaced. Staging did not
change boot policy.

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

## Select the correct paired Recovery first

`Security Mode: 1` describes the test group's policy; it does **not** show
that the current Recovery session is paired to it. On this Mac, read-only
`bless --getBoot` identifies RDXNU-Test (`/dev/disk4s8`) as the selected
startup installation; Macintosh HD is `/dev/disk4s1`. Choose Macintosh HD in
Startup Options to return to macOS. [Apple's paired recoveryOS guidance](https://support.apple.com/en-hk/guide/security/sec4cf9d63a6/web)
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

## Guarded Recovery check and installation

From primary macOS, double-click [Stage RDXNU Recovery.command](Stage%20RDXNU%20Recovery.command)
in Finder and enter the administrator password in its Terminal window. Wait
for the message confirming that the revised payload, `go`, and `install` were
staged. This stages files on test Data; it does not configure a boot object or
restart the Mac. If staging fails, stay in macOS and keep the error output.

In the **RDXNU-Test group's paired One True Recovery**, mount only its
System and Data volumes. The test System UUID is
`E29F545F-30D6-4978-81A7-A3117E41FD9B`; the test group/Data UUID is
`ABE5A23B-AF88-4032-8A51-4EF19A07708E`. The historical v2 `go` cannot
authorize this restricted-cache path. Continue only after the staging launcher
reports success and the separate v3 payload, Data-root `go`, and Data-root
`install` verify. The `install` command is not live as of this note. After
those checks pass, run this short command in Recovery Terminal:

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
It does not reboot. Do not choose RDXNU-Test for a controlled boot unless
`install` reports `RDXNU_INSTALL configured=1`.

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
