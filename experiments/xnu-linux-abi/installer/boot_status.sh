#!/usr/bin/bash
set -euo pipefail
cd -- "$(dirname -- "$0")"

# A Type=simple unit can observe the end of startup without keeping a job open.
systemctl is-system-running --wait > system-state || true
systemctl show -p FinishTimestampMonotonic --value > finish-time
systemctl --failed --plain --no-legend --no-pager > failed-units
cat /proc/1/comm > pid-one
if [[ $1 == installer ]]; then
    printf '%s\n' rdxnu-installer.target > target
    systemctl is-active rdxnu-installer-ready.service > readiness || true
else
    systemctl get-default > target
fi
systemctl is-active "$(cat target)" > target-state || true
systemctl is-active systemd-networkd.service > networkd-state || true
systemctl is-active systemd-resolved.service > resolved-state || true

# Multiple Arch sessions can share the host kernel boot ID in Tart.
started=$(systemctl show -p UserspaceTimestamp --value)
since=$(date -d "$started" +%s)
journalctl --quiet --boot --since "@$since" --priority err --no-pager --output cat > journal-errors
printf '%s\n' "$1" > complete.tmp
mv complete.tmp complete
