#!/bin/sh
# Runs the runtime in the desktop EKA2L1 through its control API.
#   emu.sh host                     start the emulator unless it is running
#   emu.sh build                    incremental build of the runtime
#   emu.sh install [EXE]            copy the built (or given) sm3dl.exe in
#   emu.sh start | stop             launch or close the game
#   emu.sh key NAME [hold_ms]       tap a key (names from GET /v1/keys)
#   emu.sh down|up NAME             press or release a key
#   emu.sh touch X Y                tap the window
#   emu.sh pointer down|move|up ID X Y
#   emu.sh shot NAME                save the screen to $SM3DL_OUT/NAME.png
#   emu.sh log [N]                  last N SM3DL lines of this run
#   emu.sh check                    print error lines of this run; fails if any
#   emu.sh smoke NAME [EXE]         install, start, wait $SM3DL_SMOKE_SECONDS,
#                                   then shot and error check
set -eu
. "$(dirname "$0")/env.sh"
umask 077
api=$EKA2L1_CONTROL/v1
drive="$EKA2L1_DATA/data/drives/e"
saves="$drive/private/e56e3d1a/save"
out=${SM3DL_OUT:-"$SM3DL_LOCAL/runs"}
mkdir -p "$out"

post() { curl -fsS -X POST "$api/$1" -d "${2:-}" >/dev/null; }
this_run() {
  LC_ALL=C awk '/SM3DL runtime start/ { n = 0 } { line[++n] = $0 }
       END { for (i = 1; i <= n; ++i) print line[i] }' "$EKA2L1_DATA/EKA2L1.log"
}
emu() { sh "$0" "$@"; }

cmd=${1:-}
[ $# -eq 0 ] || shift
case $cmd in
  host)
    curl -fsS "$api/devices" >/dev/null 2>&1 && exit 0
    cd "$EKA2L1_HOME"
    HOME=$EKA2L1_HOME CFFIXED_USER_HOME=$EKA2L1_HOME nohup \
      "$EKA2L1_APP/Contents/MacOS/EKA2L1" \
      --debug-control-port "${EKA2L1_CONTROL##*:}" >host.log 2>&1 &
    until curl -fsS "$api/devices" >/dev/null 2>&1; do sleep 1; done ;;
  build) "$(dirname "$SYMBIAN_CLI")/python" "$SM3DL_ROOT/tools/dev_build.py" ;;
  install)
    cp "${1:-$SM3DL_ROOT/runtime/.symbian/build/sm3dl.exe}" "$drive/sys/bin/sm3dl.exe" ;;
  start) post apps/0xE56E3D1A/launch ;;
  stop) curl -fsS -X DELETE "$api/session" >/dev/null ;;
  key) post input/key "{\"key\":\"$1\",\"holdMs\":${2:-120}}" ;;
  down|up) post input/key "{\"key\":\"$1\",\"action\":\"$cmd\"}" ;;
  touch) post input/touch "{\"action\":\"tap\",\"x\":$1,\"y\":$2}" ;;
  pointer) post input/touch "{\"action\":\"$1\",\"id\":$2,\"x\":$3,\"y\":$4}" ;;
  shot) curl -fsS "$api/screenshot" -o "$out/$1.png"; echo "$out/$1.png" ;;
  log) this_run | grep -a SM3DL | sed 's/.*Stdout\]: //' | tail -n "${1:-30}" ;;
  check)
    if this_run | grep -aE 'FATAL|panic|access violation|MISSED_'; then exit 1; fi
    echo "no errors" ;;
  smoke)
    emu stop 2>/dev/null || true
    sleep 2
    emu install "${2:-}"
    emu start; sleep "${SM3DL_SMOKE_SECONDS:-45}"
    emu shot "$1"
    emu check ;;
  *) sed -n '2,17p' "$0"; exit 2 ;;
esac
