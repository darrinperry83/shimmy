#!/usr/bin/bash
# Run through installer/iterate_vm.py check on the installed Arch trial root.
set -eu
systemd-run --unit="rdxnu-pids-check-$$" --wait \
    --property=TasksMax=2 --property=StandardOutput=journal+console \
    /usr/bin/bash -ec '
        IFS= read -r membership < /proc/self/cgroup
        group=/sys/fs/cgroup/${membership#0::/}
        IFS= read -r limit < "$group/pids.max"
        IFS= read -r current < "$group/pids.current"
        [[ $limit == 2 && $current == 1 ]]
        echo RDXNU_SYSTEMD_TASKSMAX_PASS
    '
