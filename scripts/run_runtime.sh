#!/bin/sh
# Builds the runtime, runs it in the shared EKA2L1 and prints its OOT3D lines
# plus trap reports and panics. Game data must already be on E:\oot3d.
# Usage: scripts/run_runtime.sh [timeout_seconds]
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/env.sh" >/dev/null 2>&1
cd "$root/runtime"
symbian app build --project . >/tmp/oot3d-build.log 2>&1 || {
  grep -E "error" /tmp/oot3d-build.log >&2
  exit 1
}
status=0
SYMBIAN_ATTACHED_TIMEOUT=${1:-60} \
  /root/.venvs/symbian/bin/symbian app run --project . >/tmp/oot3d-run.log 2>&1 || status=$?
run=$(ls -td .symbian/runs/attached-* | head -1)
grep -aiE "OOT3D|MISSED_|panic|access violation|Unimplemented" "$run/emulator.log" |
  sed "s/.*\(OOT3D\|MISSED_\)/\1/" | head -${OOT3D_LINES:-200}
echo "run=$run status=$status"
