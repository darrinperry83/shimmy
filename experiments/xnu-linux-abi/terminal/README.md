# Interactive Linux shell bring-up

## Systemd login on the Apple display

The E5541D2B checkpoint connects the existing native Apple display/HID frontend
to original Arch systemd, agetty, login/PAM and Bash using a native PTY created
before Linux-domain admission. Systemd is the domain owner and PID 1. The
frontend relays bytes and renders terminal output; it does not launch a second
shell supervisor. Root autologin and an external Arch `id` command were observed
through HID input on the display. The earlier manual shell mode also starts.
Exact artifacts and post-stop cleanup are in
[systemd-display-evidence.json](systemd-display-evidence.json).

```sh
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start --systemd
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
```

This explicit VM development session enables experimental shared-map spawn
while running. The starter saves its previous value and restores it on stop;
after an unexpected frontend exit, run `--stop` to restore the saved policy.
It refuses restoration while a Linux domain remains live. It requires the
existing VM-only HID signing policy and verified case-sensitive APFS root.
No persistent boot profile is installed. Default `--start` retains the manual
shell fixture without enabling experimental spawn.

Several units still fail, including D-Bus sockets, logind and runtime-directory
setup. This is not full init boot, networking or installer qualification.
Password authentication and physical hardware are unqualified. Automated
Ctrl-C emitted a plain `c` through the current computer-use input path; this
display checkpoint does not promote control-modifier input or full job control.
The separate scripted PTY job-control and systemd login/restart gates remain
recorded in the service-setup checkpoint.

Architecture steering: [XNU serves the Linux ABI](../LINUX-PERSONALITY.md).
XNU owns memory, task/thread execution and Apple devices, reusing the shim's
compatibility contracts inside the kernel personality. The hosted Linux-core
experiment is separate. The existing ELF/PTY path is the shell foundation.

## Background job restart correction under qualification

The full qualification on `AADF1656-F1CA-31CC-B9B2-74EB28FB8F90` exposed an
intermittent background `cat` failure: after `SIGTTIN` and `fg`, the read returned
`EINTR` and cat exited. XNU's `ttread` and `ttwrite` explicitly return `EINTR`
after signalling a background process group. The terminal overlay now requests
syscall restart for default stop dispositions in Linux processes, preserving
native Darwin behavior and the existing caught-signal path.

The scripted regression now requires two copies of `BG_CAT_RESUMED` (terminal
echo and cat output) before sending Ctrl-C. This stronger fixture passes on the
pinned Arch root under Linux. A pre-correction VM run also passed, so one pass
does not establish that the intermittent failure is fixed. Candidate
`3F1B991F-22DC-3B7D-933B-D06E401EC776` builds and its 45 source overlays audit
against the compiled kernel. Five isolated runs and three vfork-enabled runs
pass. The harness also now drains queued PTY output after reaping Bash before
checking its final markers. This revised fixture passes Linux and the terminal
group in full qualification. The full suite's individual groups pass, but its
final domain/VM cleanup deadline fails; later inspection finds both counters
zero. The investigation found the startup replay job's `OnDemand=false`
registration restarting its completed script, including fresh Linux manager
attempts during cleanup. Qualification now removes the replay registration
after startup verification. The failed runs remain preserved. Qualification
`out/qualification/1795808642305002000` passes all 19 groups with every final
cleanup counter zero. The experimental vfork switch was restored to zero.


The committed console checkpoint is `bb4af5d` on development. This next variant
adds Linux AArch64 read (63) through XNU's native descriptor/tty implementation.
It preserves the original Arch-loader and visible-console candidates in separate
output directories. No shim syscall interception is involved.

## Current interactive checkpoint

Kernel `ACDAE487-CE2B-3714-A086-65AFEA0D0660` passes the scripted original Arch
Bash PTY session and the visible keyboard-to-Bash path. Live checks cover
`echo ttyinputok`, Backspace editing, Up-arrow history, external `/usr/bin/pwd`,
stop/mount cleanup, then `echo restartok` in a new session. Hash-bound transcripts
and fixture identities are in [evidence.json](evidence.json). The shell remains
running in the disposable VM for manual use.

The native HID server owns the bootstrap service, while a monitor on its own
serial queue receives keyboard events. A mutex protects the bounded input queue
between native HID callbacks and the display loop. The live Linux relay disables
stdin with `fd=-1` while forwarding pending input to the nonblocking PTY master;
this also avoids an unqualified native `poll(events=0)` pipe case. That Linux
polling edge still needs an ABI regression/fix before claiming complete ppoll.
The frontend drains final output before closing so relay failures remain visible.

These are basic interactive PTY console gates. They do not establish caught Linux
signal frames, Ctrl-C/Ctrl-Z, complete job control, multiple virtual terminals,
systemd unit boot, networking or physical-Mac driver compatibility.

## First terminal test

`read_probe.S` is an ordinary static Linux ELF. A native parent creates a PTY,
sets canonical input and echo, makes it the child's controlling terminal, and
executes the ELF. The parent supplies `abc<erase>D<newline>` and then Ctrl-D.
The ELF checks EBADF, zero-length read, EFAULT, the resulting `abD\n` line, and
EOF. The parent requires a zero child status and unchanged native process ID.
The same fixture/parent pair passes on real AArch64 Linux in Docker. This is a
small input compatibility gate, not a shell or Apple HID keyboard implementation.
The line discipline is XNU's tty; Linux termios/ioctl translation is still needed.

```
python3 experiments/xnu-linux-abi/terminal/verify.py --linux-reference
python3 experiments/xnu-linux-abi/build_vm_baseline.py --no-lto --no-bti --with-linux-terminal
python3 experiments/xnu-linux-abi/link_vm_baseline.py --no-lto --no-bti --with-linux-terminal
```

The fixture and native parent are written to `out/terminal`. Kernel artifacts are
in `out/vmapple/baseline-no-lto-no-bti-svc-probe-elf-arch-loader-linux-console-terminal`.
Build/link does not install or boot. The existing DEVELOPMENT/VMAPPLE-only,
unsigned-ELF and no-BTI diagnostic limitations remain. `guest_boot.sh` checks the
live UUID, earlier P0/M1/Arch-loader controls and PTY test, then presents the PTY
transcript using the proven native AppleParavirtDisplay output host. It exports
`terminal-boot.log` and `terminal-display.log` through the VM share.

## Real Arch Bash target

`bash-reference.json` records the package identity and syscall numbers observed
while the original Arch Bash 5.3.20-1 runs startup and builtins on real Linux.
`trace_shell.gdb` reproduces the trace. This is noninteractive coverage only;
not every observed syscall must succeed, and a number alone does not describe
its required flags, structure layout or semantics. Original Arch Bash now reaches its interactive prompt on the mounts profile; the full command/input gates are recorded separately below.

Next stages, each with Linux reference tests and live XNU checks:

1. Streaming terminal rendering and scrollback; Apple HID keyboard events routed
   into the PTY master. Prove text entry and erase on the visible guest screen.
2. Translate Linux terminal ioctls/termios and window size; test raw/canonical
   modes, echo, EOF, nonblocking reads and Ctrl-C. Preserve the working output host.
3. Run the original Arch loader against a real dynamic executable. Implement and
   validate brk/mmap/mprotect/munmap, file open/read/close/metadata, TLS/thread
   initialization, credentials and random data according to measured needs.
4. Run Arch Bash builtins; implement Linux signal frames/actions/masks and process
   groups, with default signals and interrupted reads verified independently.
5. Fork/exec/wait, pipes, redirection and foreground/background jobs. A working
   prompt is insufficient: verify external Arch commands, pipelines, Ctrl-C,
   Ctrl-Z/fg, exit statuses, terminal restoration and repeated sessions.

The native display/PTY frontend remains Darwin code using Apple drivers; shell
and commands are Linux ELF processes using the kernel Linux personality. Keeping
the platform frontend native does not substitute a Darwin shell for Arch Bash.

## XNU runtime result

The same fixture passes on the live custom VM kernel
`713AB341-1CF9-3E1A-8601-E2D8F75E1EAF`. The ELF hash matches the real-Linux
reference. P0, M1 and original Arch-loader controls pass in the same boot, and
the PTY transcript was visually verified on the Apple display output path.
See `evidence.json`. Input is supplied by the test harness; physical keyboard
input and a running Bash session remain unproven. The bitmap output host does
not yet interpret terminal control characters such as echoed backspace; this
visible rendering limitation is separate from the verified canonical input data.


## Linux-created PTYs and the Arch installer root

The `--with-linux-mounts` profile now registers native `rddevfs` and `rddevpts`
filesystems. Linux ptmx allocation creates real XNU PTYs; XNU owns line discipline,
canonical/raw input, echo, window size, sessions, foreground groups and descriptor
lifetime. The Linux ioctl boundary converts AArch64 termios/device identities.
The same device/PTY ELF passes on Linux and the live custom kernel, including
independent instances, lock/relock, controlling-terminal attachment and `/dev/tty`.
The initial native read-only transcript result above remains historical evidence.

Build the original Arch interactive-shell fixture and native display/HID frontend:

```sh
python3 experiments/xnu-linux-abi/terminal/verify_session.py --linux-reference
python3 experiments/xnu-linux-abi/installer/vm_volume.py --mount
python3 experiments/xnu-linux-abi/installer/diagnose_vm_tty.py
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --start
# Stop the live session before running another root/mount diagnostic:
python3 experiments/xnu-linux-abi/installer/start_vm_tty.py --stop
```

The scripted session waits for Bash's prompt, supplies commands through the PTY
master, checks terminal attachment, an external Arch command, a pipeline and exit
status, then verifies native mount cleanup. Reports and hash-bound transcripts
are in `out/terminal`; a Linux reference pass alone never promotes the XNU gate.
The live frontend checks the expected APFS volume UUID/ownership and kernel UUID.
It draws a bounded VT/ASCII grid through Apple's display API and sends native HID
keyboard events to that same Linux PTY session. It has an explicit launch job
outside LaunchDaemons, so it does not yet establish a persistent init boot profile.

The basic terminal emulator and keyboard mapper pass ASan/UBSan checks. Unicode,
layout/IME policy, key repeat, caught Linux signal frames, Ctrl-C/Ctrl-Z and full
foreground/background job control require further implementation and native
qualification. This console work does not establish systemd unit boot or Linux
networking. Do not run the root systemd diagnostic while a live console owns its
runtime mounts.


### Standalone Apple HID service in the disposable VM

Apple's stock WindowServer LaunchDaemon owns `com.apple.iohideventsystem`.
The development console supplies that HID event-server role through Apple's
native HID framework and owns that one Mach service in its explicit launch job.
It unloads the disabled WindowServer job before registering the service name.
It does not run WindowServer or claim its other Mach services.

The native helper carries the HID server/monitor entitlements. Stock AMFI rejects
an ad hoc binary with these restricted entitlements, so this VM-only experiment
uses an explicit development policy:

```sh
python3 experiments/xnu-linux-abi/stage_vm_variant.py mounts --with-vm-agent --with-vm-hid-server
```

The extra flag adds `amfi_get_out_of_my_way=1` to the disposable VM boot arguments;
staging without it retains the normal diagnostic policy. The starter refuses to
run this entitled prototype without that opt-in boot profile. This is a concrete
signing/security limitation of the current proof, not a production trust model or
physical-Mac qualification. The helper and root guards reject a physical Mac.
The real Arch ELF processes still use XNU's native task/VM/PTY operations; the
native HID frontend changes no Linux application binary.

The domain-console checkpoint captures the bootstrap process's actual native
controlling terminal when stdin refers to it. The domain holds an open fileglob;
its devtmpfs console node retains the domain, so the underlying PTY cannot be
reused while mounted. Processes without a bootstrap terminal retain the existing
host-console path. Native terminal devices and line discipline handle all I/O.

`installer/diagnose_vm_root.py --console` allocates a native PTY before domain
admission and relays its output. Original systemd's later console reopen, version
message and Arch welcome text are captured, followed by the actual manager
allocation failure. This is a logging/console-lifetime gate, not full init boot.
See [domain-console-evidence.json](domain-console-evidence.json).

## Resized-display stride correction

The VM can resize beyond its configured 1024-pixel width. Forcing BGRA rows
to `width * 4` caused the host Virtualization process to abort in Metal's
`_mtlValidateStrideTextureParameters` when the live console presented a frame.
This reproduced in both systemd and shell-only modes.

The native console now lets IOSurface choose its aligned row stride and
allocation size. Rendering uses the returned stride and checks the actual
buffer layout. At 1587 by 951 pixels the surface reports 6400-byte rows and
128-byte alignment; the old forced row size was 6348 bytes.

On kernel 31A97A0C, the corrected frontend reaches the original systemd/getty/
login root shell, accepts an automated typed command and survives a clean stop
and restart. Original systemctl reports `tmp.mount` active/mounted/success,
and mountinfo shows a real tmpfs. All twelve tracked counts return to zero on
stop, and the experimental spawn gate returns to zero before restarting the
live session. Physical keyboard modifiers and complete init remain unqualified.
The kernel required no rebuild for this frontend fix. Exact identities and
retained failures are in [monitor-evidence.json](../mountnotify/monitor-evidence.json).
