#!/bin/sh
# Finder launcher for the Mac14,5 Arch candidate's Recovery helper staging.
# This copies verified scripts to RDXNU-Test Data; it does not configure boot.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
candidate="$here/../out/boot-candidates/0186fe43b32e004a-boot-35e68f979e20"
if [ -d "$candidate" ] && [ ! -L "$candidate" ]; then
    candidate=$(CDPATH= cd -- "$candidate" && pwd -P) || exit 1
fi

printf '%s\n' 'Staging the verified RDXNU-Test Recovery commands.' \
    'macOS will ask for your administrator password in this Terminal window.'

status=0
if [ ! -d "$candidate" ] || [ -L "$candidate" ]; then
    printf '\n%s\n' 'The pinned Mac14,5 Arch candidate is missing or unsafe.'
    status=1
elif /usr/bin/sudo /usr/bin/python3 "$here/stage_physical_recovery_payload.py" \
        --candidate "$candidate" --stage-revision; then
    printf '\n%s\n' 'The revised Recovery payload, go, and install commands were staged.' \
        'Boot policy and the startup selection were not changed.'
else
    status=$?
    printf '\n%s\n' 'Recovery command staging did not complete.' \
        'Do not boot RDXNU-Test using the new Arch candidate yet.'
fi

printf '\nPress Return to close this window. '
IFS= read -r ignored || :
exit "$status"
