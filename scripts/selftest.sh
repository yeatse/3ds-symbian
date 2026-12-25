#!/bin/sh
# Builds and runs the platform selftest in the EKA2L1 that `symbian app run` is
# attached to (the iOS simulator build, see docs/development.md), then checks its
# log.
# Usage: scripts/selftest.sh [--expect-trap]
#   --expect-trap  the frontend runs with OOT3D_TRAP_ENABLE=1, so the stale read
#                  and the TPIDRURO read must be reported.
set -eu
: "${EKA2L1_CONTROL:=http://127.0.0.1:8765}"
CTR_ROOT=$(cd "$(dirname "$0")/.." && pwd)
SYMBIAN_CLI=$HOME/.venvs/symbian/bin/symbian
export PATH="$HOME/.venvs/symbian/bin:$PATH"
control=$EKA2L1_CONTROL
expect_trap=0
case "${1:-}" in
  --expect-trap) expect_trap=1 ;;
  "") ;;
  *) echo "usage: $0 [--expect-trap]" >&2; exit 2 ;;
esac

# RDebug output is how the selftest reports; the default filter drops it.
filter=$(curl -sf "$control/v1/config" | python3 -c 'import json,sys; print(json.load(sys.stdin)["logFilter"])')
case "$filter" in
  *Emulated.Stdout:off*)
    filter=$(printf '%s' "$filter" | sed 's/Emulated.Stdout:off/Emulated.Stdout:trace/')
    curl -sf -X PATCH "$control/v1/config" -H 'Content-Type: application/json' \
      -d "{\"logFilter\":\"$filter\"}" >/dev/null ;;
esac
backend=$(curl -sf "$control/v1/config" | python3 -c 'import json,sys; print(json.load(sys.stdin)["cpuBackend"])')

cd "$CTR_ROOT/selftest"
SYMBIAN_ATTACHED_TIMEOUT=${SYMBIAN_ATTACHED_TIMEOUT:-90} \
  "$SYMBIAN_CLI" app run --project . >/dev/null
run=$(ls -td .symbian/runs/attached-* | head -1)
log="$run/emulator.log"

status=0
grep -a 'SELFTEST' "$log" | sed 's/.*\(SELFTEST\)/\1/' || true
if ! grep -aq 'SELFTEST end failures=0' "$log"; then
  echo "selftest did not finish cleanly" >&2
  status=1
fi
if [ "$expect_trap" = 1 ]; then
  if grep -aqE 'MISSED_RELOC .*addr=0x00100004 is_write=0' "$log"; then
    grep -a 'MISSED_RELOC ' "$log" | sed 's/.*\(MISSED_RELOC\)/\1/'
  else
    echo "missing MISSED_RELOC for 0x00100004" >&2
    status=1
  fi
  # Only dyncom hooks the TPIDRURO read.
  if grep -aq 'MISSED_TLS ' "$log"; then
    grep -a 'MISSED_TLS ' "$log" | sed 's/.*\(MISSED_TLS\)/\1/'
  elif [ "$backend" = dyncom ]; then
    echo "missing MISSED_TLS" >&2
    status=1
  fi
elif grep -aqE 'MISSED_(RELOC|TLS)|OOT3D_TRAP armed' "$log"; then
  echo "trap reported while OOT3D_TRAP_ENABLE is off" >&2
  status=1
fi
echo "backend=$backend expect_trap=$expect_trap run=$run status=$status"
exit $status
