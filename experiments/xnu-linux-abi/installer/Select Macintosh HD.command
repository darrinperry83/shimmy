#!/bin/sh
# Finder launcher for owner-authenticated normal macOS startup selection.
# This does not reboot, install a kernel, or modify boot policy.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
printf '%s\n' 'Checking the recorded Macintosh HD startup entry.'

status=0
if /usr/bin/sudo /usr/bin/python3 "$here/select_primary_startup.py" --select; then
    printf '\n%s\n' 'Macintosh HD is selected for normal startup.'
else
    status=$?
    printf '\n%s\n' 'Macintosh HD selection was not confirmed. Use Startup Options to choose Macintosh HD.'
fi

printf '\nPress Return to close this window. '
IFS= read -r ignored || :
exit "$status"
