#!/bin/sh
# Starts a fresh session and drives it from the title screen into Link's house
# on save file 1, then saves a screenshot as $OOT3D_CTL_DIR/kokiri.png.
# Usage: scripts/drive_kokiri.sh [A presses, default 60]
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/platform.sh"
ctl="$root/scripts/runtime_ctl.sh"
umask 077
out=${OOT3D_CTL_DIR:-"$OOT3D_LOCAL/drive"}
rm -f "$out/kokiri.done"
sh "$ctl" stop 2>/dev/null || true
sleep 5
sh "$ctl" start
sleep 30
until curl -s "$EKA2L1_CONTROL/v1/session" | grep -q '"running"'; do sleep 5; done
sleep 75  # title animation
sh "$ctl" key rsk; sleep 8
sh "$ctl" key lsk; sleep 3  # bottom-screen overlay on
sh "$ctl" touch 255 320; sleep 3
sh "$ctl" touch 160 318; sleep 5
sh "$ctl" key lsk; sleep 15  # overlay off
i=0
while [ "$i" -lt "${1:-60}" ]; do
  sh "$ctl" key ok 200
  sleep 3
  i=$((i + 1))
done
sh "$ctl" shot kokiri
echo done > "$out/kokiri.done"
