#!/bin/sh
# Restarts the shared EKA2L1 frontend as unit eka2l1-oot3d.
# Each NAME=VALUE argument becomes an environment variable of the new process.
set -eu
port=${EKA2L1_CONTROL_PORT:-8767}  # server only; the Mac uses the iOS simulator app
build=/root/EKA2L1/build/bin
log=/root/eka2l1-release.log

if ! systemctl is-active --quiet eka2l1-xvfb.service; then
  systemctl reset-failed eka2l1-xvfb.service 2>/dev/null || true
  systemd-run --quiet --unit eka2l1-xvfb \
    /usr/bin/Xvfb :99 -screen 0 1280x800x24 -nolisten tcp
fi
for unit in $(systemctl list-units --type=service --state=active --plain \
    --no-legend 'eka2l1-*' | awk '{print $1}'); do
  [ "$unit" = eka2l1-xvfb.service ] && continue
  systemctl stop "$unit"
  systemctl reset-failed "$unit" 2>/dev/null || true
done
systemctl reset-failed eka2l1-oot3d.service 2>/dev/null || true


extra=""
for assignment in "$@"; do
  case "$assignment" in
    *=*) extra="$extra --setenv=$assignment" ;;
    *) echo "expected NAME=VALUE: $assignment" >&2; exit 2 ;;
  esac
done
# HOME stays unset: the frontend's data root is derived from it.
# shellcheck disable=SC2086
systemd-run --quiet --unit eka2l1-oot3d \
  -p WorkingDirectory="$build" \
  -p StandardOutput=append:"$log" -p StandardError=append:"$log" \
  --setenv=DISPLAY=:99 --setenv=LIBGL_ALWAYS_SOFTWARE=1 \
  --setenv=QT_X11_NO_MITSHM=1 $extra \
  "$build/eka2l1_qt" --debug-control-port "$port"

for _ in $(seq 1 120); do
  if curl -sf "http://127.0.0.1:$port/v1/status" | grep -q '"started":true'; then
    echo "EKA2L1 ready on port $port"
    exit 0
  fi
  sleep 1
done
echo "EKA2L1 did not become ready; see $log" >&2
exit 1
