# Next physical Arch attempt — Mac14,5, build 25F80

The isolated T6020 kernel, native init, and 172-package Arch root passed their
static checks. The legacy Recovery payload still matches its original receipt;
the current helper has a separate revision path because its source differs.
**Arch has not booted on the physical Mac.** A paired Recovery check has now
been attempted, but its SIP result was not recorded. Capture that result before
any new boot authorization.

## Latest Apple-logo stall — 6 December 2026

The generated `go` script displayed that Recovery was paired to RDXNU-Test.
Only that pairing result was retained; the `sip_fs_bit_0x2` and
`staged_inspect` results are unknown. The owner then selected RDXNU-Test as
Startup Disk. It remained at the Apple logo without a loading screen. `go`
only inspects the staged files and policy: it does **not** install or authorize
the Arch candidate. The active test Preboot boot object dates from 1 December;
the current Arch candidate was staged on 6 December. Selecting Startup Disk
therefore retried the existing configured boot object.

The read-only post-attempt collector found the exact test volumes, staged
payload, and 172-package Arch root still verified. It found no new
`/.rdxnu-boot-status` on the Arch root and no new panic report. Its result is
`pre_mount_outcome_unknown`: neither the Apple logo nor the missing status
file proves whether the custom kernel began executing. The previous custom
boot also stalled at the Apple logo.

**Stop after the paired Recovery check and return to Macintosh HD. Do not
select RDXNU-Test for another boot yet.** The current Arch candidate needs a
new receipt-verified Recovery payload, a recorded test-group SIP result with
bit `0x2`, and an explicit owner-authorized `configure` before a controlled
attempt. If the next correctly configured attempt remains inconclusive, a
separate framebuffer entry checkpoint can test whether iBoot transferred
control to the collection; it intentionally halts and is not an Arch boot.

From primary macOS, double-click [Select Macintosh HD.command](Select%20Macintosh%20HD.command)
in this `installer` folder, authenticate, and type `MACOS` when prompted. It
checks the recorded primary System/Data group and restores Macintosh HD as
the normal startup selection without rebooting or changing boot policy.

## Current hold

The cache files copied to RDXNU-Test lack the `restricted` filesystem flag.
Pinned XNU requires the test boot's `CSR_ALLOW_UNRESTRICTED_FS` bit (`sip0 &
0x2`) to map those files. Permissive Security does not establish that bit. An
older display for this test group showed Permissive Security with `sip0:
absent`; the current policy must be read in paired Recovery.

The immutable legacy payload on RDXNU-Test Data contains an older
`physical_recovery.sh` without the new `sip0` guard. Its files still match its
own receipt, but the repository's source-based payload readiness check now
reports `conflict`. The existing payload must not be configured as the next
step. The [updated repository helper](physical_recovery.sh) fails closed on a
missing or insufficient `sip0` value. `stage_physical_recovery_payload.py
--stage-revision` stages it in a separately named, receipt-verified payload
without replacing the frozen legacy directory or changing boot policy.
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
`bless --getBoot` now identifies RDXNU-Test (`/dev/disk4s8`) as the
selected startup installation; Macintosh HD is `/dev/disk4s1`. Reset the
startup selection to Macintosh HD before an ordinary restart. [Apple's paired recoveryOS guidance](https://support.apple.com/en-hk/guide/security/sec4cf9d63a6/web)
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

## Boot-policy check in Recovery

In the **RDXNU-Test group's paired One True Recovery**, mount only its
System and Data volumes. The test System UUID is
`E29F545F-30D6-4978-81A7-A3117E41FD9B`; the test group/Data UUID is
`ABE5A23B-AF88-4032-8A51-4EF19A07708E`. The installer has staged and
verified the generated `go` shortcut at the root of test Data. Type just one
command in Recovery Terminal:

```sh
sh /Volumes/RDXNU*Data/go
```

The shortcut verifies the mounted target and frozen payload, displays the
test group's pairing, security, and SIP policy, then runs the staged helper's
read-only `inspect` action. It never configures a kernel or changes policy.
It also saves a small report with the pairing, SIP-bit, and inspection results
on test Data as `.rdxnu-recovery-check.*`, readable by the post-attempt
collector from primary macOS. The report is a diagnostic, not boot authority.
If test Data appears under a different Recovery mount name, use its actual
`/Volumes/<name>/go` path instead. If it reports an identity mismatch, stop.

After `go` finishes, **do not choose RDXNU-Test as Startup Disk**. Return to
Macintosh HD and keep the `RDXNU_CHECK pairing=`, `sip_fs_bit_0x2=`, and
`staged_inspect=` lines. Pairing alone does not qualify the new Arch candidate
for boot. If only the pairing line is known, repeat the check; the generated
report will preserve all three results before any new authorization.

Stop and record the `OS Pairing Status`, `Security Mode`, and `SIP Status ...
(sip0)` lines. Require **One True recoveryOS** and **Paired** for RDXNU-Test
before interpreting its SIP policy. Do not
run the staged helper's `prepare-restore` or `configure`, or `bputil -n`, at
this inspection step. `bputil -n` recreates LocalPolicy and can clear `sip0`,
so a policy display from before it would not qualify a later boot.

If `sip0` is absent or its hexadecimal value lacks bit `0x2`, the copied cache
cannot pass the pinned XNU mapping check under that policy. Establish a
target-specific policy procedure in paired Recovery, then display the exact
test group again before proceeding. A separately versioned, receipt-verified
payload with the updated helper is also required. The explicit
`--stage-revision` operation preserves the frozen legacy payload as evidence.
Only after both gates pass should the owner-authorized restore-ticket,
`kmutil configure-boot`, and controlled boot sequence be resumed.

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
