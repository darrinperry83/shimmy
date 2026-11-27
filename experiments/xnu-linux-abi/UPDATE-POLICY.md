# Updating XNU, the Linux personality and Arch userspace

Keep three independently versioned inputs and promote a tested combination.
This is the selected maintenance policy, not a claim that an automated update
pipeline or full systemd compatibility already exists.

| Track | Update input | Required validation |
| --- | --- | --- |
| XNU and Apple environment | Exact XNU source revision, SDK/KDK, Apple OS/driver build and collection identities | Build/link, driver gates, source restoration, native Darwin controls, boot and device tests appropriate to the target. |
| Linux personality | Repository revision and its reviewed ABI implementations, source hooks and regression fixtures | Reused shim contracts plus real Linux comparison and live XNU tests for each supported behavior. |
| Arch Linux ARM userspace | Exact package versions and original binary/library hashes | Loader/libc and systemd gates, followed by service/console tests as implemented. |

The release identity is the tuple of these inputs. XNU does not need a new
Linux syscall implementation merely because a new Linux kernel is released;
follow the published Linux userspace ABI and test the behavior needed by the
supported Arch packages. Conversely, a new Arch package can require an ABI
feature that an older working personality lacks. Upstream Linux source and the
existing shim provide implementation/reference material; importing a new Linux
kernel image is not the personality update mechanism.

## Keep changes reviewable

- Keep personality code in separate files. Limit XNU edits to the necessary
  integration or semantic hooks, and document why each hook is needed.
- Use the existing pinned, temporary overlay workflow: verify expected source,
  apply exact edits, build, and restore the checkout. An upstream source change
  must fail a patch clearly; never silently accept an approximate anchor.
- Reuse the shim's Linux flag, errno, structure and lifecycle contracts and its
  regressions. Kernel ports must replace userspace/JIT/exception-server
  assumptions with appropriate XNU APIs and validate the resulting backend.
- Preserve native Darwin behavior. Linux-specific semantic changes must be
  scoped to Linux processes. The filemap directory-errno change is one example.
- Keep systemd and other Arch binaries unchanged. Improve ABI support when
  their actual requirements expose a gap, and return truthful unsupported errors
  where a feature is outside the supported set.

Small, isolated hooks reduce update work but cannot guarantee source-level
stability inside XNU or compatibility with arbitrary Apple driver collections.
Driver matching remains a release gate. Existing DEVELOPMENT/VMAPPLE diagnostic
passes do not qualify a physical-hardware or production release.

## Promotion procedure

1. Preserve the last passing source/package manifest and boot candidate.
2. Change one input track where possible and build an isolated candidate.
3. Run source/driver gates, targeted regressions and native Darwin controls.
4. Boot the candidate and run the currently implemented Arch/systemd gates.
   A build or Linux-only reference pass cannot promote an XNU runtime gate.
5. Record identities, hashes, results and limitations together, then promote
   the tested combination. Keep the previous combination available for rollback.

The current systemd target and reuse map are in [systemd/README.md](systemd/README.md).

## Current checkpoint commands

```sh
python3 experiments/xnu-linux-abi/workflow.py verify
python3 experiments/xnu-linux-abi/workflow.py checkpoint
python3 experiments/xnu-linux-abi/workflow.py build
```

`verify` checks the recorded mount/console evidence, transcript hashes, source
audit and matching kernel collection. It checks historical evidence; it does not
run a new VM test. `checkpoint` preserves the verified collection and manifests
under `out/checkpoints/<kernel-uuid>/`. `build` preserves that checkpoint first,
then builds and links the current complete VM personality profile. It never
installs or boots the result and does not promote its runtime gates.

The archived collection remains verifiable after the candidate build directory
is replaced. Fresh dependency preparation is still the pinned `build_kernel.py`
workflow. Release-manifest selection and isolated dependency roots for newer XNU
versions remain to be integrated; these commands do not yet automate an upgrade.

The personality's current `uname` release is `0.1.0-rdxnu`; its version field
retains XNU's native build description. This is an ABI implementation release,
not an upstream Linux kernel version or a claim to provide that kernel's feature
set. Arch packages and XNU retain their separate pinned versions in evidence.

## Saved VM panic diagnostics

`python3 experiments/xnu-linux-abi/symbolicate_vm_panic.py <linked-collection.kc> <saved.panic>`
resolves saved program counters using the exact linked collection's symbol
addresses and KernelCache slide. It rejects a mismatched kernel UUID. Use the
archived collection for that boot: the unlinked kernel can have a different
TEXT_EXEC layout and produce incorrect names even after subtracting a slide.
The tool reads local artifacts only; it does not change VM state or boot policy.

## Short iteration boots

For a targeted VM experiment, stage with
`stage_vm_variant.py mounts --with-vm-agent --with-vm-hid-server --defer-boot-tests`.
The generated LaunchDaemon checks the live kernel UUID and VMAPPLE identity,
exports `XNU_ITERATION_READY`, and leaves the full startup suite for explicit
execution. This avoids running unrelated startup diagnostics before each
individual contract test. The command agent still requires the guest's encrypted
boot volume to be unlocked.

`qualify_vm.py <stage-name>` detects this profile and submits the unchanged
staged boot script without `--defer-tests`, then waits for its real completion
marker before running the remaining contracts. The iteration-ready marker is
never accepted as qualification. Failed runs retain their evidence.
