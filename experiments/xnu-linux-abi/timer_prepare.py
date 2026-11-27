"""Native calendar generation and timerfd wakeups; no userspace clock proxy."""
from pathlib import Path
from elf_prepare import replace_once

def overlay(root,edits):
    root=Path(root)
    path=root/'bsd/kern/rdxnu_linux_exec.h';before,data=edits[path]
    edits[path]=(before,replace_once(data.decode(),'    case EINVAL: return 22;','    case ECANCELED: return 125;\n    case EINVAL: return 22;').encode())
    path=root/'osfmk/kern/clock.c';before=path.read_bytes();s=before.decode()
    s=replace_once(s,'static LCK_MTX_DECLARE(settime_lock, &settime_lock_grp);','static LCK_MTX_DECLARE(settime_lock, &settime_lock_grp);\nuint64_t rd_linux_calendar_generation;\nextern void rd_linux_timer_clock_changed(void);')
    # Native locks serialize calendar values with our generation. Notify only
    # after restoring interrupt state; native clock and driver ABI are retained.
    segments=[('clock_set_calendar_microtime(', 'uint64_t mach_absolutetime_asleep', 'oldsecs!=secs||oldmicrosecs!=microsecs'),
              ('clock_initialize_calendar(void)', '#if HAS_CONTINUOUS_HWCLOCK', 'true'),
              ('clock_wakeup_calendar_hwclock(void)', '#endif /* HAS_CONTINUOUS_HWCLOCK */', 'mach_absolutetime_last_sleep!=0'),
              ('clock_wakeup_calendar_legacy(void)', '#endif /* ENABLE_LEGACY_CLOCK_CODE */', 'mach_absolutetime_last_sleep!=0')]
    for start,end,condition in segments:
        a=s.index(start);b=s.index(end,a);part=s[a:b]
        # Pick the last unlock: the updated calendar is about to be published.
        at=part.rindex('\tclock_unlock();');part=part[:at]+f'\tif({condition})os_atomic_inc(&rd_linux_calendar_generation,release);\n'+part[at:]
        part=replace_once(part,'\thost_notify_calendar_change();','\thost_notify_calendar_change();\n\trd_linux_timer_clock_changed();')
        s=s[:a]+part+s[b:]
    edits[path]=(before,s.encode());return edits
