#!/usr/bin/bash
# Run inside the Arch recovery root after the native VM tool prepares the target.
set -euo pipefail

slot=${1-}
if [[ $# -gt 1 || ( $# -eq 1 && ! $slot =~ ^[a-z0-9][a-z0-9-]{0,15}$ ) ]]; then
    printf 'Invalid recovery trial slot.\n' >&2
    exit 1
fi
suffix=${slot:+-$slot}
target=/mnt/arch-trial$suffix
read -r expected < "/root/rdxnu-trial-volume$suffix"
read -r actual < "$target/.rdxnu-install-target"
# XNU reports APFS by its statfs magic. The native launcher checks the UUID
# and ownership. Require a distinct device before looking at target contents.
if [[ -z "$expected" || "$actual" != "$expected" ||
      $(stat --file-system --format %t "$target") != 4253584e ||
      $(stat --format %d "$target") == "$(stat --format %d /)" ]]; then
    printf 'Install target is not the prepared APFS volume.\n' >&2
    exit 1
fi

shopt -s dotglob nullglob
for entry in "$target"/*; do
    case "${entry##*/}" in
        .fseventsd|.Spotlight-V100|.rdxnu-install-target) ;;
        *) printf 'Installation target is not empty: %s\n' "$entry" >&2; exit 1 ;;
    esac
done

pacstrap "$target" base arch-install-scripts
pacman --root "$target" --query base systemd arch-install-scripts
[[ -x "$target/usr/lib/systemd/systemd" && -x "$target/usr/bin/bash" ]]

units="$target/etc/systemd/system"
install -d "$units/getty.target.wants" "$units/console-getty.service.d" \
    "$target/etc/systemd/network"
ln -s /usr/lib/systemd/system/console-getty.service "$units/getty.target.wants/"
install -m 0644 /etc/systemd/network/20-installer.network "$target/etc/systemd/network/"
systemctl --root "$target" enable systemd-networkd.service systemd-resolved.service
ln -sfn ../run/systemd/resolve/stub-resolv.conf "$target/etc/resolv.conf"
install -m 0644 /etc/systemd/system/console-getty.service.d/20-installer.conf \
    "$units/console-getty.service.d/20-vm-trial.conf"
printf '%s\n' rdxnu-trial > "$target/etc/hostname"
printf '%s\n' "$actual" > "$target/.rdxnu-install-complete"
printf '%s\n' RDXNU_DIRECT_PACSTRAP_PASS
