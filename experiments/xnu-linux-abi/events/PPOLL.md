# Atomic temporary masks for ppoll

Original systemd's terminal acquisition loop uses ppoll with a temporary signal
mask after TIOCSCTTY reports a terminal owned by another session. The event
boundary previously rejected every non-null temporary mask with EOPNOTSUPP.

The personality now validates and copies the 64-bit Linux mask before applying
it. It saves both Linux and native masks, installs the mapped temporary mask,
and calls XNU's existing kqueue-backed poll_nocancel. UT_SAS_OLDMASK carries the
original native mask to native signal delivery; the existing Linux saved-mask
fields carry its complete 64-bit counterpart to the Linux signal frame.
Interrupted calls return EINTR, including handlers with SA_RESTART. Other
returns restore masks directly before returning to userspace. Native Mach and
Darwin poll behavior is unchanged.

The first native candidate timed out on an already-pending signal: its abort
notification had been consumed while that signal was blocked. The corrected
implementation checks pending native signals after installing the mask. When
one is eligible, it scans descriptor readiness without sleeping and returns
EINTR if no descriptor is ready. Later signal posts see the installed mask and
use the normal abort-safe native wait. The reference matrix verifies both
ready-descriptor priority and interruption of a zero-timeout empty wait.

Signals without a native BSD mapping currently have blocked-queue support, not
asynchronous handler/default delivery. Changing those bits in a temporary mask
still returns EOPNOTSUPP. Unchanged high mask bits survive signal frames and
return. Existing descriptor-count, event-mask and timeout limits remain.

Immediate polls can also check only the status of standard descriptors. Open
descriptors with no requested events do not report ordinary readiness, and a
closed descriptor returns `POLLNVAL`. This covers Rust's startup check of file
descriptors 0, 1, and 2. A blocking status-only wait still requires a native
filter that can report state changes independently of ordinary readiness.

The comparison fixture runs as root and UID 65534. Each run queues 100 blocked
SIGUSR1 instances before ppoll, atomically unmasks them during the wait, and
checks both the handler's saved mask and the restored caller mask. It also
checks ready-descriptor priority over a pending signal, zero-timeout signal
interruption, ordinary readiness, timeout, invalid descriptor-array addresses, invalid timeout
and mask arguments, and a child-sent SIGUSR2 blocked only during polling.
The identical ELF must pass the pinned Linux reference and the live XNU
candidate; no full init success is inferred from a polling contract pass.

```sh
python3 experiments/xnu-linux-abi/events/verify_ppoll_mask.py
python3 experiments/xnu-linux-abi/events/diagnose_ppoll_mask_vm.py
```

Candidate BE0D8DF1-1EBC-39F1-9832-4586D412142E passed the identical Linux
reference fixture as both credentials, plus all 25 default and 26 experimental
qualification groups. Cleanup counters converged to zero and the experimental
spawn gate restored. See ppoll-mask-evidence.json for immutable checkpoint paths
and hashes. The first candidate's missed pending wakeup is retained under
out/checkpoints/348d9d8d-8eab-3249-9c67-0fd39c8997bc. The corrected path scans
readiness without sleeping when an unmasked native signal is already pending,
then returns EINTR if no descriptor is ready.

The experimental systemd attempt spawned getty without repeating the previous
208/STDIN Operation not supported error. It did not establish a login prompt.
The diagnostic bootstrap's ownership of the console remains the next terminal
setup issue to investigate; full init boot is explicitly unqualified.
