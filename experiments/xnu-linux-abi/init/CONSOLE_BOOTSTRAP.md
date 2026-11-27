# Selecting the init console

A boot console and a controlling terminal have different lifetimes. Native
bootstrap must preserve access to the console device while allowing a getty
session to acquire it as its controlling terminal. The old systemd diagnostic
claimed its PTY with TIOCSCTTY before admission; getty then encountered EPERM
and waited for a console that the manager continued to own.

The existing root-only kern.rdxnu_linux_domain bootstrap interface now has two
commands. Command 1 retains legacy admission and captures the actual controlling
terminal when present. Command 2 explicitly selects fd 0 as the domain console.
It requires a read/write character vnode, a successful native TIOCGETA check,
and all existing root, single-thread and domain-admission gates. Pipes, ordinary
files, nonterminal character devices and read-only terminals reject. Failure
does not publish a domain or retain the input descriptor.

Selection holds the real native fileglob, preventing PTY minor reuse even after
init rearranges standard descriptors. It does not create or steal a controlling
terminal. Native driver permissions and session ownership remain authoritative.
The systemd diagnostic opens the PTY with O_NOCTTY, creates its session, selects
that open console with command 2, then enters the original Linux executable.
No Linux syscall or native process/thread layout changes are involved.

The native contract probe uses a fresh process for each admission case. It
checks that successful selection leaves /dev/tty unavailable to the bootstrap
and that a distinct native session can subsequently acquire the same PTY.
Additional cases reject a non-root caller, a read-only PTY, /dev/null, a pipe
and a read/write regular file; each failed admission must still report no
domain. The host verifier checks compiled-source identity and native domain
cleanup, and retains output.

```sh
python3 experiments/xnu-linux-abi/init/diagnose_console_bootstrap_vm.py
```

A native selection contract pass does not establish a working getty, Linux
login, full systemd boot or a production bootstrap/recovery integration. Those
need their own runtime evidence.

Candidate 1EA0C146-C5A3-3C67-B4C2-F9FDE55D4466 passed all six native
bootstrap cases, the 26 default qualification groups and 27 groups with
experimental spawning enabled. Native cleanup counters returned to zero.
The systemd attempt progressed beyond STDIN setup and now exits getty at
243/CREDENTIALS: fsopen returns ENOSYS when creating the credentials filesystem.
See console-bootstrap-evidence.json for checkpoint paths and hashes.

The first probe expected ENOTTY from /dev/null; the native driver correctly
returned ENODEV. Its initial output is retained. The final probe checks native
driver errno preservation as well as the absence of a domain after rejection.
