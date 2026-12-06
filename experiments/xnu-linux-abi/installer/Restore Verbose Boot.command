#!/bin/sh
# Finder launcher to restore the boot arguments saved before the RDXNU test.
# This does not change boot policy, the selected startup disk, or any kernel.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
tool="$here/verbose_boot_args.py"

printf '%s\n' 'Restoring the boot arguments saved before the RDXNU verbose test.' \
    'macOS will ask for your administrator password in this Terminal window.'

status=0
if [ ! -f "$tool" ] || [ -L "$tool" ]; then
    printf '\n%s\n' 'The guarded boot-argument restore tool is missing or unsafe.'
    status=1
elif /usr/bin/sudo /usr/bin/python3 "$tool" --restore; then
    printf '\n%s\n' 'The original boot arguments were restored and verified.' \
        'Boot policy and the startup selection were not changed.'
else
    status=$?
    printf '\n%s\n' 'The original boot arguments were not restored.' \
        'Keep this error output; the tool will not overwrite arguments changed elsewhere.'
fi

printf '\nPress Return to close this window. '
IFS= read -r ignored || :
exit "$status"
