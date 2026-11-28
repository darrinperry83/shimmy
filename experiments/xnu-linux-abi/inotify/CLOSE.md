# Native close notifications

On 8BF16AAF, directory inotify watches deliver named child close events.
The VFS close hook reads the parent and component name together from the
native vnode identity before acquiring the watch registry lock. The broker's
original mask (`IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_TO | IN_MOVED_FROM`)
passed on both Linux and XNU. The fixture also verifies that a read-only close
does not wake this watch, that a write does not notify before close, and that
a duplicated descriptor delays the event until final close.

## Earlier file and TTY checkpoint

Original systemd acquire_terminal requests IN_CLOSE before trying to acquire its
TTY. The previous backend supported only owned cgroup.events IN_MODIFY.
The new backend supports IN_CLOSE_WRITE and IN_CLOSE_NOWRITE for regular and
character vnodes, with native close events emitted when the file description
closes (duplicated descriptors do not generate premature events).

Watches hold XNU O_EVTONLY references. Those preserve inode identity across
hard links and renames, while being excluded from real opener counts and the
unmount busy check. Reclaim detaches watches before vnode identity destruction;
unmount produces IN_UNMOUNT followed by IN_IGNORED. Native references and domain
references are released outside the registry mutex. Close callbacks do not
perform pathname lookup or file I/O. Native process and thread layouts remain
unchanged.

The identical Linux ELF passes against Linux 6.8 and live XNU candidate
C6D12A32-354D-3A25-81EC-71BD27A7A534. It checks final-dup close, write-vs-read
classification, epoll readiness, undersized reads, multiple observers, fork,
hard-link/rename identity, mask updates, one-shot retirement, unmount with a live
watch and PTY close. Existing cgroup notifications and original Arch Bash job
control pass on the same candidate. See close-evidence.json for hashes and logs.

```sh
python3 experiments/xnu-linux-abi/inotify/verify_close.py
python3 experiments/xnu-linux-abi/inotify/diagnose_close_vm.py
```

C6D12A32 covered file and TTY close notifications. Later VFS hooks added
named directory events. Unsupported requested masks still return an error.

The bounded original-systemd attempt still fails getty setup. Its last failure
now includes ppoll with a temporary signal mask returning EOPNOTSUPP; the
acquire_terminal wait loop uses that operation after failing to acquire a TTY
already owned by another session. A close-watch pass is not a getty or full init
boot pass.
