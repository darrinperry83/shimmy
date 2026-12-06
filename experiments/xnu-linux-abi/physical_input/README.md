# Offline physical keyboard input prototype

This directory tests a possible native process-1 path from Apple HID keyboard
events to the existing Arch systemd PTY. It is **not part of the staged boot
candidate**. Building it does not open an HID event server, sign a boot binary,
touch an APFS volume, or change boot policy.

Run `sh experiments/xnu-linux-abi/physical_input/build.sh` from the repository
root. The script compiles and executes a synthetic USB keyboard usage test on a
real local PTY, then **links but never runs** an HID server integration binary.
Outputs stay in this directory's ignored `out/` folder. The local test passed
on the Mac14,5 host. The linked binary imports only IOKit, CoreFoundation and
libSystem; `nm -u` confirms the IOKit event-server and event accessors resolve.
It does not import Foundation or the private HID.framework used by the earlier
VM frontend.

The event server shape follows [Apple's IOHIDEventSystemMonitor.c](https://github.com/apple-oss-distributions/IOHIDFamily/blob/main/tools/IOHIDEventSystemMonitor.c):
`IOHIDEventSystemCreate`, `IOHIDEventSystemOpen` with a direct callback,
`IOHIDEventSystemCopyServices`, then a CFRunLoop. The callback observes
keyboard-page events without filtering them and feeds a bounded queue. The
queue reuses the existing `terminal/keyboard.h` US ASCII mapping. The local
PTY test covers letters, Shift, Ctrl-C, Ctrl-Z, Alt, Backspace, arrow escape
bytes, key-up suppression, page filtering and whole-sequence overflow. The
drain rejects a PTY master without `O_NONBLOCK` before taking the queue lock;
the test checks that rejection and then delivers the queued bytes after
restoring nonblocking mode.

## Physical gates

- The server is **never opened in this prototype's build or test**. Whether a
  custom early process 1 can register `com.apple.iohideventsystem` before
  launchd, discover the built-in keyboard service, and receive an event is
  unknown. A nonfatal integration should report server-open, service count,
  and first built-in key milestones; systemd startup must continue if HID
  initialization fails.
- Apple's [monitor tool entitlements](https://github.com/apple-oss-distributions/IOHIDFamily/blob/main/tools/IOHIDEventSystemMonitor-Entitlements.plist)
  include `com.apple.iohideventsystem.server` and several other private HID
  rights. The direct callback removes the separate event-monitor client used
  in the VM, but the minimal entitlement set and its acceptance by the
  physical boot's signing policy are unproved. The earlier VM frontend needed
  a relaxed AMFI development profile. No entitlement is requested here.
- The built-in Mac14,5 keyboard's `AppleHIDTransportHIDDevice` reports
  `RequiresTCCAuthorization=Yes` in the live IORegistry. Ordinary `IOHIDDevice`
  access therefore cannot be assumed to work in early boot without tccd. The
  event-server route still needs its own authorization test.
- The callback currently accepts any usage-page 7 keyboard event. It does not
  bind events to the built-in keyboard's service identity, handle non-US
  layouts, or prove control-key delivery on physical hardware. It also leaves
  the existing PTY output-to-display question open. A visible Arch login
  requires both physical input and visible output.

The frozen `physical_bootstrap/rdxnu_init.c` remains output-only. A later,
separate boot candidate can integrate this library after the first physical
attempt produces evidence. That candidate needs a target-bound runtime receipt,
offline dependency/signing audit, and a controlled physical keyboard test before
claiming an interactive Arch userspace.
