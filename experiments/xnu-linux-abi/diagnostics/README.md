# Temporary abort tracing

`abort_trace.c` is an investigation aid for the pinned VM userspace. It is not
installed by the normal boot path. Its hardcoded loader offsets are valid only
for libc SHA256 `6ab264fb4e8df9942b0fb75b48fcd5c30b2f081d8dfaa6c25d7be1d3fce5b2ab`.
Do not use it against another version.

The diagnostic interposes abort/assertion and changes termination; its output
cannot qualify the unmodified application. The original launcher was restored
and the preload removed after each run.

The captured assertion is `clock_gettime(map_clock_id(clock_id), &ts) == 0` in
systemd's now(). A wrapper observed an invalid errno value, -1, on CLOCK_MONOTONIC.
A direct retry succeeds. The kernel return path still needs investigation.

The temporary kernel trace was removed after isolating the entry collision. In
the archived diagnostic builds only,
`kern.rdxnu_clock_trace` controls recording and `kern.rdxnu_clock_log`
reads the last 256 records. Only root may use either interface. Tracing must be
turned off after the experiment. This records no guest strings or file contents.

The three-phase candidate `5E45B0C1-F501-39B5-AEDC-ABB1D3CC4BFB`
reproduced the assertion on attempt 3 (two earlier attempts reached the bounded
timeout). For native PID 1061, the final original-libc clock call and the raw
retry both recorded zero immediately after storing the saved x0 result. This
narrows the investigation to the later return path or userspace observation;
it does not establish the root cause. Raw logs and the unmarked interposer are
in that UUID's local checkpoint directory.

Record tags: `0x100000000 | p_ladvflag` means entry (pc holds ESR; result holds
incoming x0); a clock ID means the computed result before the setter;
`0x200000000` means saved x0 after the setter; `0x300000000` means saved x0
at the native authentication wrapper before return. The latter adds a C call
with all incoming x0–x18 preserved and changes timing even with recording off.
These hooks are absent from the dispatch-order fix candidate.

The next candidate, `A7F95279-3A4D-34B6-B9E2-30288BCDE9AE`, captured a return
at libc's post-SVC PC with x0=1 and no matching dispatcher entry. The direct
`entry/probe.c` test then reproduced it deterministically: native XNU returned
1 for both forms of x16=0x80000000, while Linux returned zero. The native
platform handler is noreturn and resumes via thread_exception_return, so its
unreachable panic did not exclude this path. `entry/README.md` describes the
resulting dispatch-order correction. Diagnostic hooks were removed.
