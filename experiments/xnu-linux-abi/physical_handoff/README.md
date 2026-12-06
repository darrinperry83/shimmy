# Non-halting physical entry handoff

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

For a physical boot attempt, use the unmodified validated collection and
the existing verbose boot, serial and kernel startup logs. A visible marker
should be added in XNU source only after `PE_create_console()` and
`PE_init_printf(FALSE)` in `arm_init_sptm.c`, when normal console setup has
mapped the framebuffer. The marker above is only an offline branch exercise.
Display firmware may overwrite a tile even if it appears, and a missing tile
would not prove iBoot failed to enter the collection. No physical runtime
result has been observed.
