# Build a kernel for the running Mac

This is the native XNU experiment, separate from the repository's `build.sh`
user-space shim. The command below identifies the running Apple silicon Mac's
XNU machine configuration, checks it against the matching Apple KDK, and builds
an isolated kernel for that configuration. A separate command links the full
stock driver set into an offline boot collection. Neither command installs a
kernel, changes startup policy, or establishes an Arch boot.

## Current release scope

The source, KDK and SDK are pinned to **macOS 26.5.1, build 25F80**. Run this on
the Mac being targeted while it is booted into its stock macOS kernel, with
Xcode's macOS 26.5 SDK and Python 3.9 or newer available. A Mac on another
OS build needs a separately pinned source/KDK/SDK profile; changing a model
string or reusing another Mac's KDK is not a valid build. The target Mac must
have a physical Apple silicon XNU configuration present in both the pinned XNU
source and KDK. The build command checks the running kernel UUID against the
matching KDK release kernel before compiling.

From the repository root:

```sh
python3 experiments/xnu-linux-abi/build_for_mac.py
python3 experiments/xnu-linux-abi/build_for_mac.py --build
python3 experiments/xnu-linux-abi/build_for_mac.py --profile linux
python3 experiments/xnu-linux-abi/build_for_mac.py --profile linux --build
python3 experiments/xnu-linux-abi/link_for_mac.py
python3 experiments/xnu-linux-abi/link_for_mac.py --link
```

The first and third commands are read-only plans. Inspect the detected model,
board, machine configuration, build, SDK and KDK matches. `--build` prepares
pinned sources and the KDK if necessary and compiles a DEVELOPMENT kernel.
The default `probe` profile contains the early Linux syscall probe. The `linux`
profile additionally compiles the experimental Linux ELF, syscall, mount and
physical init-selection personality using the pinned startup bridge for the
detected configuration. It first builds the machine-matched probe baseline.
Each build records a target-bound receipt under
`experiments/xnu-linux-abi/out/host-builds/25F80/<model>-<board>-<machine>/`.
Compilation can take substantial disk space and time. No administrator or
Recovery authorization is needed for these commands. The `link_for_mac.py`
default command is a read-only plan and requires the Linux personality receipt
for this host. Its explicit `--link` action inventories this Mac's running
stock boot collection and loaded drivers, links the compiled kernel with the
exact stock driver identifiers through the matching KDK, then checks the
output's kernel UUID and every retained driver UUID. It writes the collection
and receipt under the same target directory. It does not stage the collection.

The machine configuration is taken from the running stock kernel's
`RELEASE_ARM64_<machine>` suffix and independently checked against the
`arm-io` device tree. `hw.model` and the board ID identify the Mac but are not
substitutes for the XNU configuration. The KDK must include a development
kernel and support archive for that same configuration, and its release kernel
UUID must equal the running stock kernel UUID. A mismatch stops the build.

On the recorded Mac14,5, the offline link produced 357 exact stock fileset
identifiers: the experimental kernel plus 356 unchanged stock driver UUIDs.
Its SHA-256 is `0186fe43b32e004a100f0806a00d8d68b7015d6d563252620cfa138a867b1a2b`,
identical to the collection staged for the controlled T6020 attempt. This
verifies the build and link procedure for that host; it does not prove that
the stock drivers operate with the modified kernel.

The resulting artifact is an **offline collection**, not a qualified Arch boot.
The `linux` profile has broader source code than the probe profile, but its
physical startup remains untested on other Macs. Booting on another Mac still
needs a target-specific native init/root handoff and runtime, paired Recovery
authorization, and a physical boot test. Those steps currently exist only as
an unbooted T6020 experiment for one Mac14,5; this command does not invoke
them. Another macOS build also needs its own pinned startup bridge and release
profile.

If the plan rejects the Mac, keep its model, board, macOS build, machine
configuration and missing-KDK reason. The correct next development task is to
add and test a matching release profile, not to force a different machine
configuration into the existing build.
