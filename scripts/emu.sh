#!/bin/sh
# Runs a game in the desktop EKA2L1 through its control API: emu.sh GAME ...
#   host                     start the emulator, muted, unless it is running
#   quit                     end the emulator
#   build                    incremental build of the runtime
#   install [EXE]            copy the built (or given) executable in
#   start | stop             launch or close the game
#   key NAME [hold_ms]       tap a key (names from GET /v1/keys)
#   down|up NAME             press or release a key
#   touch X Y                tap the window
#   pointer down|move|up ID X Y
#   shot NAME                save the screen to $GAME_OUT/NAME.png
#   log [N]                  last N lines of the game in this run
#   check                    print error lines of this run; fails if any
#   smoke NAME [EXE]         install, start, play what games/GAME/env.sh says,
#                            then shot, perf.csv copy and error check. The saves
#                            are put back if they changed.
set -eu
GAME=${1:-}
. "$(dirname "$0")/env.sh"
shift
umask 077
api=$EKA2L1_CONTROL/v1
drive="$EKA2L1_DATA/data/drives/e"
exe=$GAME.exe
saves="$drive/private/$(echo "${GAME_UID#0x}" | tr A-F a-f)/save"
out=${GAME_OUT:-"$GAME_LOCAL/runs"}
mkdir -p "$out"

post() { curl -fsS -X POST "$api/$1" -d "${2:-}" >/dev/null; }
this_run() {
  LC_ALL=C awk '/ runtime start/ { n = 0 } { line[++n] = $0 }
       END { for (i = 1; i <= n; ++i) print line[i] }' "$EKA2L1_DATA/EKA2L1.log"
}
emu() { sh "$0" "$GAME" "$@"; }

cmd=${1:-}
[ $# -eq 0 ] || shift
case $cmd in
  host)
    curl -fsS "$api/devices" >/dev/null 2>&1 && exit 0
    config="$EKA2L1_DATA/config.yml"
    sed -i '' 's/^audio-master-volume: .*/audio-master-volume: 0/' "$config"
    grep -q '^audio-master-volume: 0$' "$config" || { echo "cannot mute" >&2; exit 1; }
    cd "$EKA2L1_HOME"
    HOME=$EKA2L1_HOME CFFIXED_USER_HOME=$EKA2L1_HOME nohup \
      "$EKA2L1_APP/Contents/MacOS/EKA2L1" \
      --debug-control-port "${EKA2L1_CONTROL##*:}" >host.log 2>&1 &
    until curl -fsS "$api/devices" >/dev/null 2>&1; do sleep 1; done ;;
  quit) pkill -9 -f "debug-control-port ${EKA2L1_CONTROL##*:}\$" ;;
  build)
    "$(dirname "$SYMBIAN_CLI")/python" "$CTR_ROOT/common/tools/dev_build.py" \
      "$GAME_ROOT/runtime" ;;
  install)
    # With the heap limit of the phone package; the SDK's own is 1 MB.
    "$(dirname "$SYMBIAN_CLI")/python" "$CTR_ROOT/common/tools/phone_heap.py" \
      "${1:-$GAME_ROOT/runtime/.symbian/build/$exe}" "$drive/sys/bin/$exe" \
      >/dev/null ;;
  start) post "apps/$GAME_UID/launch" ;;
  stop) curl -fsS -X DELETE "$api/session" >/dev/null ;;
  key) post input/key "{\"key\":\"$1\",\"holdMs\":${2:-120}}" ;;
  down|up) post input/key "{\"key\":\"$1\",\"action\":\"$cmd\"}" ;;
  touch) post input/touch "{\"action\":\"tap\",\"x\":$1,\"y\":$2}" ;;
  pointer) post input/touch "{\"action\":\"$1\",\"id\":$2,\"x\":$3,\"y\":$4}" ;;
  shot) curl -fsS "$api/screenshot" -o "$out/$1.png"; echo "$out/$1.png" ;;
  log)
    tag=$(echo "$GAME" | tr a-z A-Z)
    this_run | grep -a "$tag" | sed 's/.*Stdout\]: //' | tail -n "${1:-30}" ;;
  check)
    if this_run | grep -aE 'FATAL|panic|access violation|MISSED_'; then exit 1; fi
    echo "no errors" ;;
  smoke)
    name=$1
    emu stop 2>/dev/null || true
    sleep 2
    before=$(mktemp -d)
    cp -Rp "$saves" "$before/save"
    emu install "${2:-}"
    emu start
    smoke_play
    emu shot "$name"
    emu stop; sleep 4
    cp "$drive/$GAME/perf.csv" "$out/$name.csv" 2>/dev/null || true
    if diff -r "$before/save" "$saves" >/dev/null; then
      echo "saves unchanged"
    else
      cp -Rp "$before/save/." "$saves/"; echo "saves put back, copy in $before"
    fi
    emu check ;;
  *) sed -n '2,20p' "$0"; exit 2 ;;
esac
