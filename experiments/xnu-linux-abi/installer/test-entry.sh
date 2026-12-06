#!/bin/sh
# Run from the RDXNU System volume in its paired Recovery Terminal.
set -eu

case "${1:-test}" in
    test) payload=rdxnu-entry-checkpoint ;;
    restore) payload=rdxnu-boot ;;
    *) printf '%s\n' 'Usage: test-entry [test|restore]' >&2; exit 2 ;;
esac

system=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
info=$(diskutil info -plist "$system")
group=$(printf '%s\n' "$info" | plutil -extract APFSVolumeGroupID raw -)
system_uuid=$(printf '%s\n' "$info" | plutil -extract VolumeUUID raw -)
mountpoint=$(printf '%s\n' "$info" | plutil -extract MountPoint raw -)
[ "$mountpoint" = "$system" ] && [ "$group" != "$system_uuid" ] || {
    printf '%s\n' 'Run this script from the root of the RDXNU System volume.' >&2
    exit 1
}

data=$(diskutil info -plist "$group" | plutil -extract MountPoint raw -)
if [ -z "$data" ]; then
    diskutil mount "$group" >/dev/null
    data=$(diskutil info -plist "$group" | plutil -extract MountPoint raw -)
fi
[ -n "$data" ] || { printf '%s\n' 'Could not mount RDXNU Data.' >&2; exit 1; }
record=$data/$payload/recovery-target.plist
[ "$(/usr/libexec/PlistBuddy -c 'Print :SystemVolume' "$record")" = "$system_uuid" ] &&
    [ "$(/usr/libexec/PlistBuddy -c 'Print :VolumeGroup' "$record")" = "$group" ] || {
        printf '%s\n' 'The staged kernel belongs to a different volume group.' >&2
        exit 1
    }
exec /bin/sh "$data/$payload/physical_recovery.sh" configure
