#!/bin/sh
# Authorize a staged, machine-specific XNU collection from paired Recovery.
set -eu

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

# Pinned XNU permits the shared-cache mapping with either this test group's
# CSR_ALLOW_UNRESTRICTED_FS bit or a root-owned SF_RESTRICTED cache vnode.
# Check every pinned cache file: a partial flag update is not a boot gate.
require_sip_unrestricted_fs() {
    sip0=$(printf '%s\n' "$1" | LC_ALL=C sed -nE \
        's/^[[:space:]]*SIP Status:.*\(sip0\):[[:space:]]*([[:xdigit:]]+)[[:space:]]*$/\1/p')
    case "$sip0" in
        ''|*[!0123456789abcdefABCDEF]*)
            fail 'The test-group SIP policy has no unambiguous hexadecimal sip0 value.' ;;
    esac
    [ "${#sip0}" -le 16 ] || fail 'The test-group sip0 value exceeds 64 bits.'
    [ "$((0x$sip0 & 2))" -eq 2 ] ||
        fail 'The test-group SIP policy does not allow unrestricted filesystem access (sip0 bit 0x2).'
    printf 'Verified test-group sip0 includes CSR_ALLOW_UNRESTRICTED_FS (0x2).\n'
}

cache_restricted() {
    cache_root=$1
    for cache_directory in "$cache_root" "$cache_root/System" \
        "$cache_root/System/Library" "$cache_root/System/Library/dyld"; do
        [ -d "$cache_directory" ] && [ ! -L "$cache_directory" ] || return 1
    done
    root_device=$(/usr/bin/stat -f '%d' "$cache_root" 2>/dev/null) || return 1
    case "$root_device" in ''|*[!0-9]*) return 1 ;; esac
    for name in \
        dyld_shared_cache_arm64e \
        dyld_shared_cache_arm64e.01 \
        dyld_shared_cache_arm64e.02.dylddata \
        dyld_shared_cache_arm64e.03.dyldreadonly \
        dyld_shared_cache_arm64e.04.dyldlinkedit \
        dyld_shared_cache_arm64e.05 \
        dyld_shared_cache_arm64e.06.dylddata \
        dyld_shared_cache_arm64e.07.dyldreadonly \
        dyld_shared_cache_arm64e.08.dyldlinkedit \
        dyld_shared_cache_arm64e.09 \
        dyld_shared_cache_arm64e.10.dylddata \
        dyld_shared_cache_arm64e.11 \
        dyld_shared_cache_arm64e.12.dyldlinkedit; do
        cache_file=$cache_root/System/Library/dyld/$name
        [ -f "$cache_file" ] && [ ! -L "$cache_file" ] || return 1
        owner=$(/usr/bin/stat -f '%u' "$cache_file" 2>/dev/null) || return 1
        group_owner=$(/usr/bin/stat -f '%g' "$cache_file" 2>/dev/null) || return 1
        flags=$(/usr/bin/stat -f '%f' "$cache_file" 2>/dev/null) || return 1
        device=$(/usr/bin/stat -f '%d' "$cache_file" 2>/dev/null) || return 1
        [ "$owner" = 0 ] && [ "$group_owner" = 0 ] &&
            [ "$device" = "$root_device" ] || return 1
        case "$flags" in ''|*[!0-9]*) return 1 ;; esac
        [ "$((flags & 524288))" -eq 524288 ] || return 1
    done
}

require_cache_access() {
    if cache_restricted "$2"; then
        printf 'Verified all 13 root-owned test-System dyld cache files carry SF_RESTRICTED.\n'
    else
        require_sip_unrestricted_fs "$1"
    fi
}

require_paired_policy() {
    printf '%s\n' "$1" | grep -qi 'one true recoveryOS' &&
        printf '%s\n' "$1" | grep -Eqi 'OS Pairing Status[[:space:]]*:[[:space:]]*Paired([[:space:]]|$)' ||
        fail 'This Recovery session is not verified as One True Recovery paired to the test group.'
}

require_permissive_policy() {
    printf '%s\n' "$1" | grep -Eqi '^[[:space:]]*Security Mode:[[:space:]]*Permissive([[:space:]]+Security)?([[:space:]]*\(smb0[[:space:]]*&&[[:space:]]*smb1\):[[:space:]]*1)?[[:space:]]*$' ||
        fail 'The RDXNU volume group is not in Permissive Security.'
}

action=${1:-inspect}
case "$action" in
    inspect|prepare-restore|configure) ;;
    *) fail 'Usage: physical_recovery.sh [inspect|prepare-restore|configure]' ;;
esac

[ "$(id -u)" = 0 ] || fail 'Run from Terminal in macOS Recovery.'
[ "$(sysctl -n kern.hv_vmm_present)" = 0 ] || fail 'Physical Apple silicon is required.'
directory=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
if [ "$action" = configure ] && [ -f "$directory/entry-checkpoint.json" ]; then
    fail 'This entry checkpoint intentionally halts and is not an Arch boot candidate.'
fi
record=$directory/recovery-target.plist
field() {
    /usr/libexec/PlistBuddy -c "Print :$1" "$record"
}

model=$(field Model)
group=$(field VolumeGroup)
system=$(field SystemVolume)
data=$(field DataVolume)
primary=$(field PrimaryGroup)
build=$(field Build)
expected=$(field SHA256)
collection=$directory/kernel.development.t6020.kc

[ "$(sysctl -n hw.model)" = "$model" ] || fail 'Mac model does not match the staged kernel.'
[ "$group" = "$data" ] && [ "$group" != "$primary" ] && [ "$system" != "$data" ] ||
    fail 'Invalid test-group record.'

check_mount() {
    info=$(diskutil info -plist "$1") || fail "Volume is unavailable: $1"
    actual_uuid=$(printf '%s\n' "$info" | plutil -extract VolumeUUID raw -)
    actual_group=$(printf '%s\n' "$info" | plutil -extract APFSVolumeGroupID raw -)
    actual_mount=$(printf '%s\n' "$info" | plutil -extract MountPoint raw -)
    [ "$actual_uuid" = "$2" ] && [ "$actual_group" = "$group" ] && [ "$actual_mount" = "$1" ] ||
        fail "Unexpected APFS volume at $1"
}

target=$(diskutil info -plist "$system" | plutil -extract MountPoint raw -)
[ -n "$target" ] || fail 'Mount the RDXNU System volume in Recovery first.'
check_mount "$target" "$system"
check_mount "$(dirname -- "$directory")" "$data"
system_info=$(diskutil info -plist "$system")
container=$(printf '%s\n' "$system_info" | plutil -extract APFSContainerReference raw -)
version=$target/System/Library/CoreServices/SystemVersion.plist
if [ ! -f "$version" ] && [ -f "$target/.IAPhysicalMedia" ]; then
    version=$target/System/Library/CoreServices/SystemVersion-disabled.plist
fi
[ "$(/usr/libexec/PlistBuddy -c 'Print :ProductBuildVersion' "$version")" = "$build" ] ||
    fail 'The target boot environment is from a different macOS build.'
[ "$("$directory/sha256" "$collection")" = "$expected" ] || fail 'Kernel collection digest mismatch.'

policy=$(/usr/bin/bputil -d -v "$group" 2>&1) || fail "$policy"
require_paired_policy "$policy"
printf 'Verified paired One True Recovery for %s, build %s.\n' "$target" "$build"
if [ "$action" = inspect ]; then
    exit 0
fi

board=$(field Board) || fail 'The staged kernel record is missing its Apple hardware board.'
printf '%s\n' "$board" | LC_ALL=C grep -Eq '^j[0-9]+[a-z0-9]*ap$' ||
    fail 'The staged kernel record has an invalid Apple hardware board.'
target_type=$(sysctl -n hw.targettype 2>/dev/null | LC_ALL=C tr '[:upper:]' '[:lower:]')
if [ -n "$target_type" ] && [ "$target_type" != "$board" ] && [ "$target_type" != "${board%ap}" ]; then
    fail 'The Mac target type does not match the staged hardware board.'
fi
volumes=$(diskutil apfs list -plist "$container")
preboot=''
index=0
while volume=$(printf '%s\n' "$volumes" | plutil -extract "Containers.0.Volumes.$index.APFSVolumeUUID" raw - 2>/dev/null); do
    role=$(printf '%s\n' "$volumes" | plutil -extract "Containers.0.Volumes.$index.Roles.0" raw - 2>/dev/null || :)
    if [ "$role" = Preboot ]; then
        [ -z "$preboot" ] || fail 'Multiple Preboot volumes in the target container.'
        preboot=$volume
    fi
    index=$((index + 1))
done
[ -n "$preboot" ] || fail 'Could not find Preboot in the target APFS container.'
preboot_info=$(diskutil info -plist "$preboot")
mountpoint=$(printf '%s\n' "$preboot_info" | plutil -extract MountPoint raw -)
if [ -z "$mountpoint" ] && [ "$action" = prepare-restore ]; then
    diskutil mount "$preboot" >/dev/null
    preboot_info=$(diskutil info -plist "$preboot")
    mountpoint=$(printf '%s\n' "$preboot_info" | plutil -extract MountPoint raw -)
fi
[ -n "$mountpoint" ] || fail 'Mount the target container’s Preboot volume first.'
restore=$mountpoint/$group/Restore
[ -d "$restore" ] && [ ! -L "$mountpoint/$group" ] && [ ! -L "$restore" ] ||
    fail 'Expected a real Restore directory for the RDXNU volume group.'
ticket=$restore/apticket.$board.im4m
source="$restore/Firmware/Manifests/restore/macOS Customer Software Update/apticket.$board.im4m"
[ -s "$source" ] && [ ! -L "$source" ] || fail "Missing the staged restore manifest for $board."
personalized=false
for file in "$restore"/apticket."$board".*.im4m; do
    identifier=${file##*/apticket."$board".}
    identifier=${identifier%.im4m}
    case "$identifier" in ''|*[!0-9a-fA-F]*) continue ;; esac
    if [ -s "$file" ] && [ ! -L "$file" ]; then personalized=true; fi
done
[ "$personalized" = true ] || fail "Missing the personalized restore ticket for $board."
if [ "$action" = prepare-restore ] && [ ! -e "$ticket" ] && [ ! -L "$ticket" ]; then
    cp -n "$source" "$ticket"
fi
[ -s "$ticket" ] && [ ! -L "$ticket" ] || fail "The root restore manifest for $board is missing or invalid."
source_hash=$("$directory/sha256" "$source") || fail "Could not hash the staged restore manifest for $board."
ticket_hash=$("$directory/sha256" "$ticket") || fail "Could not hash the root restore manifest for $board."
[ "$source_hash" = "$ticket_hash" ] || fail "The root restore manifest for $board is different."
printf 'Verified the global and personalized restore tickets for %s.\n' "$board"
[ "$action" = configure ] || exit 0

require_permissive_policy "$policy"
require_cache_access "$policy" "$target"
/usr/bin/kmutil configure-boot --compress --volume "$target" --custom-boot-object "$collection"
policy=$(/usr/bin/bputil -d -v "$group" 2>&1) || fail "$policy"
require_paired_policy "$policy"
require_permissive_policy "$policy"
require_cache_access "$policy" "$target"
printf '%s\n' "$policy" | grep -Ei '\(coih\):[[:space:]]*[[:xdigit:]]{96}[[:space:]]*$' ||
    fail 'kmutil completed, but the custom boot object hash could not be verified.'
printf 'Custom boot object recorded. Expected running kernel UUID %s.\n' "$(field KernelUUID)"
