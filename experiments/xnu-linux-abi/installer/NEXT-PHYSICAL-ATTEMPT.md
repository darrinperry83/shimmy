# Next physical Arch attempt — Mac14,5, build 25F80

The isolated T6020 kernel, native init, and 172-package Arch root passed their
static checks. The staged Recovery payload still matches its original receipt,
but the current-source readiness gate reports a conflict as explained below.
**Arch has not booted on the physical Mac.** The first local step is a
read-only check of the test group's boot policy in its paired One True Recovery.

## Current hold

The cache files copied to RDXNU-Test lack the `restricted` filesystem flag.
Pinned XNU requires the test boot's `CSR_ALLOW_UNRESTRICTED_FS` bit (`sip0 &
0x2`) to map those files. Permissive Security does not establish that bit. An
older display for this test group showed Permissive Security with `sip0:
absent`; the current policy must be read in paired Recovery.

The immutable payload on RDXNU-Test Data contains an older
`physical_recovery.sh` without the new `sip0` guard. Its files still match its
own receipt, but the repository's source-based payload readiness check now
reports `conflict`. The existing payload must not be configured as the next
step. The [updated repository helper](physical_recovery.sh) fails closed on a
missing or insufficient `sip0` value; it has not been copied into a new payload.
The older `finish_physical_install.sh` and `test-entry.sh` flows target earlier
boot experiments and are not the next Arch attempt.

The preboot evidence baseline at
`experiments/xnu-linux-abi/out/installer/physical-attempt-baseline.json` was
already captured. It records the exact test and Arch volume UUIDs, a
read-only test System, a verified Arch root and staged payload, no native boot
status file, and no recent panic reports. It is a local generated artifact and
is not committed to Git.

## When physically at the Mac

Enter the **RDXNU-Test group's paired One True Recovery**. Mount only its
System and Data volumes. The test System UUID is
`E29F545F-30D6-4978-81A7-A3117E41FD9B`; the test group/Data UUID is
`ABE5A23B-AF88-4032-8A51-4EF19A07708E`. Use the Data volume's actual
Recovery mount path if it differs from the path below. These commands only
inspect the staged target and display its policy:

```sh
D='/Volumes/RDXNU-Test - Data/rdxnu-arch-attempt-1316c8cd-a918-3136-bbd7-585213331127'
/bin/sh "$D/physical_recovery.sh" inspect
/usr/bin/bputil -d -v ABE5A23B-AF88-4032-8A51-4EF19A07708E
```

Stop and record the `Security Mode` and `SIP Status ... (sip0)` lines. Do not
run the staged helper's `prepare-restore` or `configure`, or `bputil -n`, at
this inspection step. `bputil -n` recreates LocalPolicy and can clear `sip0`,
so a policy display from before it would not qualify a later boot.

If `sip0` is absent or its hexadecimal value lacks bit `0x2`, the copied cache
cannot pass the pinned XNU mapping check under that policy. Establish a
target-specific policy procedure in paired Recovery, then display the exact
test group again before proceeding. If bit `0x2` is present, a separately
versioned, receipt-verified Recovery payload carrying the updated helper is
still needed. The current staging tool refuses to replace the frozen payload;
preserve it as evidence. Only then should the owner-authorized restore-ticket,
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
