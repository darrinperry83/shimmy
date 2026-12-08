#!/bin/sh
# Finder launcher for staging the pinned stock 25F80 XNU boot control.
# Staging does not configure boot, select a startup disk, or restart.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
tool="$here/stage_stock_kdk_control.py"

printf '%s\n' 'Preparing the stock XNU control for RDXNU-Test.' \
    'This only copies verified files to the protected test Data volume.' \
    'macOS will ask for an administrator password in this Terminal window.'

status=0
if [ ! -f "$tool" ] || [ -L "$tool" ]; then
    printf '\n%s\n' 'The guarded stock control staging tool is missing or unsafe.'
    status=1
elif /usr/bin/sudo /usr/bin/python3 "$tool" --stage; then
    printf '\n%s\n' 'The stock control and short Recovery command were staged.' \
        'Boot policy and startup selection were not changed.'
else
    status=$?
    printf '\n%s\n' 'Stock control staging did not complete.' \
        'Keep this error output for diagnosis.'
fi

printf '\nPress Return to close this window. '
IFS= read -r ignored || :
exit "$status"
