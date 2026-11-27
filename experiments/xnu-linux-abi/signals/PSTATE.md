# Linux signal PSTATE on XNU

The original Arch Bash job-control stress test exposed a real signal-return
failure. On diagnostic kernel 985DD784-9D26-3FB6-BAEF-3814DD3759CD, Bash PID 1864
returned from a handler with PSTATE 0x20001800. That is NZCV plus SSBS and the
legal BTYPE_C value 0x800. The old validator accepted only NZCV and SSBS,
returned EINVAL, and deliberately posted SIGSEGV as its bad-frame response.
The retained trace is `out/checkpoints/985dd784-9d26-3fb6-baef-3814dd3759cd/bash-badframes.log`.
This establishes the cause of the captured Bash crash; it does not by itself
resolve the separate earlier `fg: current: no such job` observation.

The Linux boundary now accepts NZCV, SSBS, DIT and all four BTYPE encodings.
Privileged modes, interrupt masks and unsupported frame contents still reject.
XNU's generic ARM_THREAD_STATE64 setter copies NZCV and preserves other native
PSTATE bits. After using it for the general registers, the personality uses
XNU's authenticated set_user_saved_state_cpsr helper to update only the supported
EL0 bits. The native execution mode and privileged/control bits are preserved.
Signal entry selects the Linux-compatible call branch type; signal return
restores the saved user flags. Native Mach/Darwin thread-state policy is unchanged.
No native process/thread structure offsets change.

The bit definitions are checked against XNU's constants at compile time. Compare
[Linux v6.8's public PSTATE definitions](https://github.com/torvalds/linux/blob/v6.8/arch/arm64/include/uapi/asm/ptrace.h),
[Linux signal handling](https://github.com/torvalds/linux/blob/v6.8/arch/arm64/kernel/signal.c),
and [Linux user-register validation](https://github.com/torvalds/linux/blob/v6.8/arch/arm64/kernel/ptrace.c).

`verify_pstate.py` builds a glibc Linux ELF and runs it as root and UID 65534 on
the pinned Linux reference. `diagnose_pstate_vm.py` runs that identical ELF in
isolated native domains with both credentials. Eight valid frame cases cover
NZCV, SSBS, DIT, each nonzero BTYPE and their combination. The landing code has
a BTI jc hint, reads NZCV before modifying flags, and reads DIT directly, so
accepting a frame while discarding those bits does not pass. Two negative cases
request an interrupt-mask bit or privileged mode and must terminate with SIGSEGV.
The test requires the VM's CPU to support the DIT register; it does not add DIT
or BTI to the personality's advertised HWCAP values or qualify BTI enforcement.

`kern.rdxnu_linux_badframes` is a bounded, read-only, root-only diagnostic ring.
It records rejected frame metadata (kind 1 delivery, kind 2 return), not ordinary
successful signal traffic. Deliberately invalid tests create expected records;
use a before/after snapshot and PID identities when investigating other crashes.
Passing this test does not establish complete signal compatibility, full init
boot, a working systemd getty or physical keyboard job-control behavior.

The fixed kernel 4B80FD3F-BD05-3C32-A341-76A9F2DA8204 passed the root and
UID 65534 matrices, 100 repetitions of the original Bash job-control fixture
(50 per spawn setting), and 20 repetitions through `terminal/stress_jobs_vm.py`.
The job-control runs added no rejected signal frames. The default 23-group and
experimental 24-group qualification runs passed, with all tracked native objects
released and the spawn gate restored. See `pstate-evidence.json` for retained
checkpoint paths and hashes. The earlier missing-current-job observation did
not recur in these runs; its independent cause has not been established.

Run the durable stress command from the repository root after mounting the
fixture volume and stopping the live development console:

```sh
python3 experiments/xnu-linux-abi/terminal/stress_jobs_vm.py --iterations 20
```

It verifies the original fixture hashes and current compiled source audit,
alternates the default and experimental spawn settings, restores the prior
setting, checks native object cleanup, and preserves per-case output plus a
before/after rejected-frame snapshot. It stops on the first failed case.
