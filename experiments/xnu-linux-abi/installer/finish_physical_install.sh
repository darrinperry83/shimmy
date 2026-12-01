#!/bin/sh
# Run automatically when the RDXNU installer is selected in Startup Options.
set -eu

system=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd -P)
if [ "$(id -u)" != 0 ] || [ "$(sysctl -n kern.hv_vmm_present)" != 0 ]; then
    printf '%s\n' 'Open this installer from Apple Startup Options.' >&2
    exit 1
fi

info=$(diskutil info -plist "$system")
group=$(printf '%s\n' "$info" | plutil -extract APFSVolumeGroupID raw -)
system_uuid=$(printf '%s\n' "$info" | plutil -extract VolumeUUID raw -)
info=$(diskutil info -plist "$group")
data=$(printf '%s\n' "$info" | plutil -extract MountPoint raw -)
if [ -z "$data" ]; then
    diskutil mount "$group" >/dev/null
    info=$(diskutil info -plist "$group")
    data=$(printf '%s\n' "$info" | plutil -extract MountPoint raw -)
fi
[ -n "$data" ] || exit 1
payload=$data/rdxnu-boot
helper=$payload/physical_recovery.sh
record=$payload/recovery-target.plist
[ "$(/usr/libexec/PlistBuddy -c 'Print :SystemVolume' "$record")" = "$system_uuid" ] || exit 1
[ "$(/usr/libexec/PlistBuddy -c 'Print :VolumeGroup' "$record")" = "$group" ] || exit 1

/bin/sh "$helper" inspect
printf '\n%s\n' 'Finish RDXNU installation' \
    'Continuing enables Apple’s custom-kernel policy for the RDXNU volume group.' \
    'Enter your Mac owner credentials when Apple prompts.'
printf 'Press Return to continue, or Ctrl-C to cancel. '
IFS= read -r confirmation
[ -z "$confirmation" ] || exit 1

/bin/sh "$helper" prepare-restore
/usr/bin/bputil -n -v "$group"
/bin/sh "$helper" configure

# Restore the ordinary startup entry only after the custom object is recorded.
/sbin/mount -u -w "$system"
version=$system/System/Library/CoreServices/SystemVersion.plist
disabled=$system/System/Library/CoreServices/SystemVersion-disabled.plist
if [ -f "$disabled" ] && [ ! -e "$version" ]; then
    mv "$disabled" "$version"
fi
if [ -f "$system/.IAPhysicalMedia" ]; then
    mv "$system/.IAPhysicalMedia" "$system/IAPhysicalMedia-disabled.plist"
fi
printf '\n%s\n' 'RDXNU kernel authorized. Restart and select RDXNU-Test to boot it.'
