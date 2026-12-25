#!/bin/sh
# Runs the runtime in the desktop EKA2L1 through its control API.
#   emu.sh host                     start the emulator unless it is running
#   emu.sh build                    incremental build of the runtime
#   emu.sh install [EXE]            copy the built (or given) oot3d.exe in
#   emu.sh start | stop             launch or close the game
#   emu.sh key NAME [hold_ms]       tap a key (names from GET /v1/keys)
#   emu.sh down|up NAME             press or release a key
#   emu.sh touch X Y                tap the window
#   emu.sh pointer down|move|up ID X Y
#   emu.sh shot NAME                save the screen to $OOT3D_OUT/NAME.png
#   emu.sh log [N]                  last N OOT3D lines of this run
#   emu.sh check                    print error lines of this run; fails if any
#   emu.sh smoke NAME [EXE]         install, play from the title into Link's
#                                   house on save 1, then shot, perf.csv copy,
#                                   error check and save comparison
set -eu
. "$(dirname "$0")/env.sh"
umask 077
api=$EKA2L1_CONTROL/v1
drive="$EKA2L1_DATA/data/drives/e"
saves="$drive/private/e56eba06/save"
out=${OOT3D_OUT:-"$OOT3D_LOCAL/runs"}
mkdir -p "$out"

post() { curl -fsS -X POST "$api/$1" -d "${2:-}" >/dev/null; }
this_run() {
  awk '/OOT3D runtime start/ { n = 0 } { line[++n] = $0 }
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
      "$EKA2L1_SRC/build/host/bin/EKA2L1.app/Contents/MacOS/EKA2L1" \
      --debug-control-port "${EKA2L1_CONTROL##*:}" >host.log 2>&1 &
    until curl -fsS "$api/devices" >/dev/null 2>&1; do sleep 1; done ;;
  build) "$(dirname "$SYMBIAN_CLI")/python" "$OOT3D_ROOT/tools/dev_build.py" ;;
  install)
    cp "${1:-$OOT3D_ROOT/runtime/.symbian/build/oot3d.exe}" "$drive/sys/bin/oot3d.exe" ;;
  start) post apps/0xE56EBA06/launch ;;
  stop) curl -fsS -X DELETE "$api/session" >/dev/null ;;
  key) post input/key "{\"key\":\"$1\",\"holdMs\":${2:-120}}" ;;
  down|up) post input/key "{\"key\":\"$1\",\"action\":\"$cmd\"}" ;;
  touch) post input/touch "{\"action\":\"tap\",\"x\":$1,\"y\":$2}" ;;
  pointer) post input/touch "{\"action\":\"$1\",\"id\":$2,\"x\":$3,\"y\":$4}" ;;
  shot) curl -fsS "$api/screenshot" -o "$out/$1.png"; echo "$out/$1.png" ;;
  log) this_run | grep -a OOT3D | sed 's/.*Stdout\]: //' | tail -n "${1:-30}" ;;
  check)
    if this_run | grep -aE 'FATAL|panic|access violation|MISSED_'; then exit 1; fi
    echo "no errors" ;;
  smoke)
    name=$1
    emu stop 2>/dev/null || true
    sleep 2
    rm -rf "$out/$name.save"
    cp -R "$saves" "$out/$name.save"
    emu install "${2:-}"
    emu start; sleep 45
    emu key rsk; sleep 4; emu key rsk; sleep 5          # title, file select
    emu key lsk; sleep 2; emu touch 127 320; sleep 3    # stacked: save 1
    emu touch 79 319; sleep 2; emu key lsk; sleep 60    # start, top only
    emu shot "$name"
    emu stop; sleep 4
    cp "$drive/oot3d/perf.csv" "$out/$name.csv" 2>/dev/null || true
    emu check
    diff -r "$out/$name.save" "$saves" && echo "saves unchanged" ;;
  *) sed -n '2,19p' "$0"; exit 2 ;;
esac
