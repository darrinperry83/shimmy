# Non-halting physical entry handoff

## Stock and source-built XNU controls — 8 December 2026

The next physical XNU trial uses the exact stock 25F80 Mac14,5 boot KC
extracted from the Macintosh HD Preboot entry. Its embedded kernel UUID
`24CFFB64-4032-38AF-AD6A-48C74B5137BD` matches the running macOS
`kern.uuid`; the 357-entry fileset has SHA-256
`ae3f7e0a11ec1f0f4b70b5a4bb893634783d5ed05bf1ff43e0be64ae7599a244`
and passes `kmutil inspect`. The [machine-specific stock staging tool](../installer/stage_stock_kdk_control.py)
copies it to RDXNU-Test Data without configuring boot. The generated `stock`
Recovery command checks paired Recovery, exact volume identity, current m1n1
policy hash, restore tickets, and the staged KC before one controlled
configuration. See the [physical next steps](../installer/NEXT-PHYSICAL-ATTEMPT.md).
After a configuration, [the read-only verifier](verify_configured_stock_control.py)
reads the selected test-group policy and active Preboot object, decompresses
its `fuos` payload in memory, and checks that the embedded KC exactly matches
the pinned stock SHA-256 and kernel UUID. This proves the configured object
contains the intended collection, not that XNU executed. The decoder was
checked against the previous diagnostic object and recovered its exact source
KC SHA-256 and 357 fileset entries.

An isolated source-built T6020 control is also linked and verified offline.
On the pinned prepared local XNU source and KDK inventory, the build sequence
is:

```sh
python3 experiments/xnu-linux-abi/physical_handoff/build_clean_t6020_control.py
python3 experiments/xnu-linux-abi/physical_handoff/link_clean_t6020_control.py
python3 experiments/xnu-linux-abi/physical_handoff/verify_clean_t6020_control.py
```

The builder and linker refuse to overwrite existing output. The ignored
prepared source and KDK inventory are required; these commands do not turn a
fresh clone into a general per-Mac installer.

Its DEVELOPMENT kernel UUID is `C0D40589-97D9-3697-B9B1-DDDD88BC0CAC`,
and its KC UUID is `1062DB20-3D75-FE6A-DE67-30B12087727B`. It uses the
stock startup entry, no Linux personality overlays, no LTO, and disabled BTI
enforcement. All 356 stock driver UUIDs remain unchanged. It is **not** a
pristine Apple source build: the prepared XNU source includes reconstructed
`SEPHibernator` runtime support needed for stock driver linkage. The stock
KC is therefore the stronger first control. Neither this source-built KC nor
its kernel has a physical boot result yet.

The read-only [evidence helper](record_xnu_control_evidence.py) records the
preboot panic set under ignored local output and compares it after the trial.
It cannot conclude that XNU never started when no new report appears. The
test System lacks `/sbin/launchd`, so a fresh Process 1 exec panic would be
positive XNU/root-mount evidence, not a successful desktop or Arch boot.

## Mac14,5 console and root-mount diagnostic collection

The `console-root-diagnostic` build is an **offline diagnostic**, separate from
the configured Arch boot candidate. It compiles the same pinned 25F80 T6020
physical Linux personality from an isolated XNU copy and adds three
unconditional messages:

| Message | Source position | What its appearance proves |
| --- | --- | --- |
| `RDXNU DIAG C1 console initialized` | Immediately after `PE_create_console()` and `PE_init_printf(FALSE)` | XNU initialized the console and reached the later video-console text acquisition that replays the message. |
| `RDXNU DIAG M1 pre-root mount` | Immediately before each `vfs_mountroot()` call | BSD initialization reached a root-mount attempt. Repetition suggests mount retries. |
| `RDXNU DIAG M2 root mounted` | After `vfs_mountroot()` succeeds | A root filesystem mounted; later root authentication or init can still fail. |

The diagnostic calls `PE_initialize_console(NULL, kPETextMode)` at C1. Normal
graphics boot suppresses console text, so merely calling `printf` after
`PE_create_console()` would not make a reliable visible marker. The text-mode
request uses XNU's mapped video console and the usual `vcattach()` replay path.
The C1 message may therefore appear later than the C1 call. Its absence does
not establish that XNU failed to reach `PE_create_console()`; it might stop
before `vcattach()` or fail to display video. The pinned XNU normally attaches
the video console before `bsd_init()` attempts the root mount, so a root-mount
retry alone would not explain the missing C1 and M1 if text output worked.
This build does not rely on
`-v` or any custom NVRAM boot argument.

On the pinned Mac14,5 / j414cap / T6020 host, the offline build and link are:

```sh
python3 experiments/xnu-linux-abi/physical_handoff/build_diagnostic.py
python3 experiments/xnu-linux-abi/physical_handoff/link_diagnostic.py
python3 experiments/xnu-linux-abi/physical_handoff/verify_diagnostic.py
```

The builder copies `out/xnu` and the prior physical build objects under
`out/physical-handoff/console-root-diagnostic`, fixes copied dependency paths,
applies temporary overlays there, and restores that isolated source copy after
compilation. The linker uses the already inventoried stock KDK drivers and
writes only to that diagnostic output directory. Both commands refuse to
overwrite an existing diagnostic KC or receipt.

The completed local artifact is
`out/physical-handoff/console-root-diagnostic/console-root-diagnostic.kc`.
`diagnostic-kernel.json`, `console-root-diagnostic.json`, and
`console-root-verification.json` pin the source, kernel, collection, machine,
and stock driver identities. The independent verifier reruns `kmutil inspect`
and checks the embedded kernel UUID plus every stock driver UUID. A passing
offline check alone is **not** a physical boot result. The owner configured
this diagnostic KC and booted it once on 8 December; the screen remained at
the static Apple logo with no visible markers. The owner subsequently
restored the Arch candidate through the guarded `install` command. The source
requests visible text mode for diagnosis, but the failed display result does
not establish whether XNU reached the marker calls.

The `-v` test again showed only the static logo on RDXNU-Test. The separate
hash-pinned diagnostic payload has been staged through the candidate-specific
[Stage Console Diagnostic.command](../installer/Stage%20Console%20Diagnostic.command)
launcher. It protected the test Data folder and staged the short `diag2`
Recovery command, which can mount the exact test System and Preboot if needed.
Staging did not change the boot selection. `diag2` verified paired Recovery
and the then-current Arch policy before configuring the diagnostic. Because
the later Arch reinstall produced a new custom hash, the old `diag2` pin is
stale and should not be rerun for another physical trial.
The generic current candidate installer is bound to a different KC hash and
must not silently substitute this artifact.

## Payload-free m1n1 handoff control

[verify_m1n1_control.py](verify_m1n1_control.py) checks a local, non-release,
non-chainloading m1n1 build from pinned Asahi commit
`5d915bad073d11bac9b349a1796155b35ddaf4a5`. Its raw image is 5,046,272
bytes, starts at `0x800`, and has SHA-256
`b1d9a434da1ef5b3dddeac4e926d9dcf3d471d5236398fff33aa421b87c7c822`.
The verifier reconstructs the raw image from ELF load segments to reject an
appended payload. This binary is a handoff control; it is not an XNU kernel or
an Arch boot. It physically booted to a visible `Running proxy` screen on 8
December.

The guarded [host staging tool](../installer/stage_m1n1_handoff_control.py)
has a read-only default; its explicit `--stage` publishes only root-owned
pinned files and a short Recovery command to the exact test Data volume. The
[Finder launcher](../installer/Stage%20Handoff%20Control.command) invokes this
staging action with administrator authentication. Staging does not configure
boot or select a startup disk. The generated Recovery command checks the
current Arch policy hash, exact test volumes, paired One True Recovery,
restore tickets, and payload hashes before offering typed `HANDOFF`. It uses
Asahi's raw `kmutil configure-boot` flags, then verifies a changed policy hash
and Preboot object. The guarded `install` can restore the Arch candidate after
one trial. On 8 December, the staged payload and command verified on test
Data, and a privileged read confirmed the prior Arch policy hash. In paired
Recovery `kmutil` installed a new raw object, but the staged command's final
file lookup failed because it omitted the `kernelcache.custom.` prefix. A
read-only check found the new root-owned object in the active test Preboot
cache directory and byte-matched its embedded raw image to the pinned build.
The source lookup is corrected; the already staged command is not. The owner
booted the control and photographed its visible m1n1 console and `Running
proxy` line. A later privileged read-only policy check matched the new
object's hash. The control proves this group's custom-object handoff and its
own screen output, while the custom XNU boot remains unproven. [The physical
next-step guide](../installer/NEXT-PHYSICAL-ATTEMPT.md)
has the short Recovery command and interpretation.

## Boot-preserving source marker

`prepare_console_marker.py` produces a separate overlay for
`osfmk/arm64/sptm/arm_init_sptm.c`. It verifies that the source still calls
`PE_create_console()` and `PE_init_printf(FALSE)` at the expected point and
that the normal video console maps physical VRAM through
`ml_io_map_unmappable`. The injected code calls the normal `kprintf` and
`printf` paths only when `rdxnu_physical_stage=1` is in the boot arguments.
It makes no raw framebuffer access and leaves an ordinary boot without that
argument on the same control path.

```sh
python3 experiments/xnu-linux-abi/physical_handoff/prepare_console_marker.py \
  experiments/xnu-linux-abi/out/xnu \
  experiments/xnu-linux-abi/out/physical-handoff/source-marker/arm_init_sptm.c
```

The stage JSON pins the three reviewed XNU source hashes and the overlay
hash. It records source preparation, with no claim of compilation or boot.
The existing T6020 compile command can compile just the overlay into a
separate object:

```sh
python3 experiments/xnu-linux-abi/physical_handoff/compile_console_marker.py \
  experiments/xnu-linux-abi/out/physical-handoff/source-marker/arm_init_sptm.json \
  experiments/xnu-linux-abi/out/xnu/BUILD/obj/DEVELOPMENT_ARM64_T6020/compile_commands.json \
  experiments/xnu-linux-abi/out/physical-handoff/source-marker/arm_init_sptm.o
```

The compile receipt records a successful T6020 arm64e translation unit
compile. It explicitly keeps `linked_collection_proof`,
`physical_boot_observed`, and `installed` false. A separate T6020 kernel
build must use this overlay to link the marker. The current physical
collection has **not** been rebuilt with it. Once linked and booted, the
distinctive log line is `RDXNU PHYS STAGE: console ready`. It proves normal
console setup was reached, not that Arch userspace launched.

## Entry-time branch experiment

`make_nonhalting_entry.py` takes a hash-pinned Mac14,5 / j414cap / 25F80
T6020 collection bundle and writes a **separate** collection with a visible
entry marker. It does not install or authorize that collection. The original
entry's first `bti c` stays in place. A direct branch at entry+4 reaches a
short payload in verified unused executable space, paints a white 96×96 tile
at (32,32) using the BootArgs pointer in `x1`, replays the displaced
`mov x8, #4`, and branches back to entry+8. Non-primary CPU entries bypass
the paint and also resume the original entry path.

The input must match the exact T6020 KDK locore instructions checked by the
builder, including its `x1` to `x26` BootArgs transfer. It refuses a changed
entry, a changed collection hash or embedded kernel UUID, a relocation in the
payload, a nonzero payload destination, or an out-of-range branch. The output
has a new outer collection UUID while all embedded kernel/driver identities
stay unchanged. `verify_nonhalting_entry.py` independently checks the two
branch destinations and confines all changed bytes to the entry branch,
unused tail payload and outer UUID. Run `kmutil inspect` on the output as an
additional offline collection check.

```sh
python3 experiments/xnu-linux-abi/physical_handoff/make_nonhalting_entry.py \
  --allow-unverified-early-framebuffer \
  /path/to/final/T6020-bundle /path/to/new/nonhalting.kc
python3 experiments/xnu-linux-abi/physical_handoff/verify_nonhalting_entry.py \
  /path/to/new/nonhalting.json
kmutil inspect --boot-path /path/to/new/nonhalting.kc \
  --no-variant-extension --no-header
```

**This diagnostic collection is not a safe physical boot candidate.**
`BootArgs.Video.v_baseAddr` is a physical address. XNU normally maps that
framebuffer in `initialize_screen()` during console setup, after this entry
probe. An iBoot/SPTM mapping may exist at entry, but that has not been
verified. The early store could fault before XNU's exception vectors are
installed and prevent a boot. The CLI therefore requires an explicit flag
even to make the offline diagnostic. The `nonhalting` report field means the
payload contains a return branch; it does not guarantee runtime safety.

The white-tile probe remains only an offline branch exercise. Display firmware
could overwrite a tile even if it appeared, and a missing tile would not prove
iBoot failed to enter the collection. The validated console/root diagnostic
was physically booted, but no marker was observed; an entry-stage control must
avoid the unverified early framebuffer address.
