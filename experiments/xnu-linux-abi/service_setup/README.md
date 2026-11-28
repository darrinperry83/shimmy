# Native service setup and console login

`identity.inc` implements Linux setuid/setgid, setreuid/setregid and
setresuid/setresgid rules in a single native kauth credential update. XNU owns
effective, real and saved IDs, security tokens, MAC authorization, set-id taint
and real-UID process accounting. Invalid or unauthorized tuples leave the
entire credential unchanged. Supplementary membership remains authoritative for
native file opens when the primary gid changes. Linux IDs colliding with native
sentinels and unrepresentable group counts are explicitly refused.

Process priority queries/changes resolve only processes in the caller's Linux
domain and use native getpriority/setpriority. Group/user aggregates remain
unsupported. Native nice values back the Linux raw `20 - nice` return convention.
Relative nanosleep/clock_nanosleep and monotonic absolute sleeps use XNU's
interruptible wait with a fixed deadline, signal interruption and remaining-time
copyout. Calendar absolute sleeps and additional clock types remain unsupported.

The ELF loader allows set-id executables only when their bits would not change
the current effective UID or GID, allowing already-root PAM helpers. A real
privilege transition returns `EACCES` before replacing the current image. Real
and effective ID differences set `AT_SECURE`; glibc removes unsafe loader
environment variables. Full privilege-changing ELF exec remains unqualified.

The shared `identity_probe.c` fixture covers saved-ID permissions, atomic
refusals, group-authorized file access, fork/exec and shared-map-spawn isolation,
priority permissions, elapsed sleep time and signal interruption, inert set-id
exec, secure auxiliary vectors and loader-environment filtering. The separate
native login fixture exercises original systemd, agetty, login/PAM and Bash over
a PTY. It requires root command output and Bash job control in two distinct
login shells separated by logout/restart. It never replaces PAM configuration.

```
python3 experiments/xnu-linux-abi/service_setup/verify_identity.py
python3 experiments/xnu-linux-abi/service_setup/diagnose_identity_vm.py
# Under the explicit experimental shared-map-spawn gate:
python3 experiments/xnu-linux-abi/service_setup/diagnose_login_vm.py
```

These contracts do not establish a complete init boot, complete capabilities,
networking, installation or hardware support. Qualification records the exact
live kernel and fixture hashes and requires final native resource counts of zero.

Candidate `E5541D2B-BC02-39D4-9011-BA66B07921D3` passes all 28 default
and 30 experimental qualification groups, including two root login sessions
with Bash job control and getty restart. The installer unit uses root autologin;
password authentication is not qualified. All nine native resource counters
return to zero and the experimental spawn gate returns to its prior value.
Exact kernel, fixture and qualification hashes are recorded in
[login-evidence.json](login-evidence.json). The display frontend still uses the
earlier manual shell; this acceptance runs over a native PTY.

## Earlier resource-limit and supplementary-group checkpoint

Linux `prlimit64`/`setrlimit` now accept `RLIMIT_MEMLOCK` through XNU's native
`dosetrlimit`. That updates both the native process limit and its Mach VM user
wiring limit. Native privilege checks and limit inheritance remain in charge.
For an experimental shared-map spawn child, its process limit is updated while
the parent's borrowed map quota is left intact. XNU's exec path installs the
child's limit on its fresh map. Memory-locking operations in a borrowed map
remain unimplemented.
This batch does not implement Linux memory-locking syscalls or qualify their
page-accounting and error semantics.

Linux `getgroups`/`setgroups` use XNU credential updates and authorization. Darwin
stores the effective gid in the first native group slot, so Linux supplementary
groups are separately retained for the ABI view, copied on fork and preserved
across Linux exec. An explicit empty supplementary list still leaves Darwin's
effective-gid slot intact. Explicit Linux lists are sorted, including duplicates.
Memberd resolution is disabled when setting an explicit group list.

The native group array bounds this implementation: at most `NGROUPS - 1`
supplementary entries can be set. Larger otherwise-valid Linux lists return
`EOPNOTSUPP`; they must not be accepted without native authorization coverage.
The Linux-valid gid colliding with Darwin's `KAUTH_GID_NONE` sentinel also returns
`EOPNOTSUPP`. Linux's invalid all-ones gid returns `EINVAL` without changing groups.
Full Linux capabilities and thread credentials remain separate work. The current
supported Linux task model has one native thread.

The shared glibc-linked fixture tests memory-limit validation, readback, fork/exec
inheritance, unprivileged hard-limit denial, group-list size queries, empty and
duplicate lists, pointer errors, fork isolation and exec preservation. The native
supervisor pauses the fixture and inspects its actual Darwin credential array
before acknowledging it, so a Linux-only cached list cannot produce a pass.

Candidate `CD7AD273-882C-3A6D-90F5-087A6223AE4A` passes the same fixture as root
and UID 65534 on XNU, with native credentials observed by the supervisor. With
experimental shared-map spawn enabled, separate child exit and exec tests verify
private resource-limit values and unchanged parent limits. The default-disabled
configuration also passes the ordinary fork/exec and credential tests.

All 21 qualification groups pass with zero final cleanup counts. Exact fixtures,
logs and source audit are bound in [evidence.json](evidence.json). The original
systemd no longer reports the `RLIMIT_MEMLOCK` or supplementary-group discovery
failures. It next reports capability setup, credential mounts, runtime-directory
setup and OOM adjustment requirements. Its multi-user target message is observed,
but getty repeatedly exits/restarts: no working systemd login or full init boot
is claimed. Complete Linux credentials, capability enforcement and memory-wiring
syscalls remain unqualified.
