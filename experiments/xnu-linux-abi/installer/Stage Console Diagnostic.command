#!/bin/sh
# Finder launcher for the separate Mac14,5 console/root diagnostic payload.
# Staging copies verified files to test Data; it does not configure boot.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
tool="$here/stage_console_root_diagnostic.py"

printf '%s\n' 'Preparing the separate RDXNU-Test console diagnostic.' \
    'The test Data folder will become root owned so its Recovery command cannot be replaced.' \
    'macOS will ask for your administrator password in this Terminal window.'

status=0
if [ ! -f "$tool" ] || [ -L "$tool" ]; then
    printf '\n%s\n' 'The guarded diagnostic staging tool is missing or unsafe.'
    status=1
elif /usr/bin/sudo /usr/bin/python3 "$tool" --publish; then
    printf '\n%s\n' 'The verified diagnostic and short Recovery command were staged.' \
        'The test Data folder is protected. Boot policy and startup selection were not changed.'
else
    status=$?
    printf '\n%s\n' 'Diagnostic staging did not complete.' \
        'Keep this error output for diagnosis.'
fi

printf '\nPress Return to close this window. '
IFS= read -r ignored || :
exit "$status"
