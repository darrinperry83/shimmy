#!/bin/sh
# Finder launcher for the owner-authenticated, test-only startup selection.
# This does not reboot, configure a kernel, or modify boot policy.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
printf '%s\n' 'Checking the registered RDXNU-Test startup entry.'

status=0
if /usr/bin/sudo /usr/bin/python3 "$here/select_paired_recovery.py" --select; then
    printf '\n%s\n' 'RDXNU-Test was selected for the next paired Recovery entry.' \
        'Shut down fully. From the off state, hold the power button once.' \
        'At Startup Options choose Options, then Continue.'
else
    status=$?
    printf '\n%s\n' 'RDXNU-Test selection was not confirmed. Stay with Macintosh HD.'
fi

printf '\nPress Return to close this window. '
IFS= read -r ignored || :
exit "$status"
