#!/bin/sh
# Drives a runtime session in the shared EKA2L1 through its control API.
#   runtime_ctl.sh start [timeout_s]   build, install and launch in the background
#   runtime_ctl.sh key NAME [hold_ms]  tap a key (names from GET /v1/keys)
#   runtime_ctl.sh down|up NAME        press or release a key
#   runtime_ctl.sh touch X Y [hold_ms] tap the window at X, Y
#   runtime_ctl.sh shot NAME           save the guest screen to $out/NAME.png
#   runtime_ctl.sh frames              last frame count the GSP logged
#   runtime_ctl.sh log [N]             most frequent OOT3D lines since start
#   runtime_ctl.sh stop                close the session
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
api=http://127.0.0.1:${EKA2L1_CONTROL_PORT:-8767}/v1
log=/.local/share/EKA2L1/EKA2L1.log
out=${OOT3D_CTL_DIR:-/tmp/drive}
mkdir -p "$out"
post() { curl -sf -X POST "$api/input/$1" -H 'Content-Type: application/json' -d "$2" >/dev/null; }
since() { tail -n +"$(cat "$out/start")" "$log"; }
case "${1:-}" in
  start)
    wc -l < "$log" > "$out/start"
    cd "$root/runtime"
    SYMBIAN_ATTACHED_TIMEOUT=${2:-3000} nohup /root/.venvs/symbian/bin/symbian app run \
      --project . > "$out/run.log" 2>&1 &
    ;;
  key) post key "{\"key\":\"$2\",\"action\":\"tap\",\"holdMs\":${3:-400}}" ;;
  down|up) post key "{\"key\":\"$2\",\"action\":\"$1\"}" ;;
  touch) post touch "{\"x\":$2,\"y\":$3,\"action\":\"tap\",\"holdMs\":${4:-400}}" ;;
  shot) curl -sf "$api/screenshot" -o "$out/$2.png" && echo "$out/$2.png" ;;
  frames) since | grep -a "gsp vblanks=" | tail -1 | sed 's/.*frames=\([0-9]*\).*/\1/' ;;
  log) since | grep -a "OOT3D" | grep -av "IPC\|GetServiceHandle\|gpu program" |
         sed 's/.*\(OOT3D\)/\1/' | sort | uniq -c | sort -rn | head -"${2:-30}" ;;
  stop) curl -sf -X DELETE "$api/session" >/dev/null ;;
  *) sed -n '2,10p' "$0"; exit 2 ;;
esac
