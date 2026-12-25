#!/bin/sh
# Idempotent workspace setup for a game: setup.sh GAME. Never touches the game
# files themselves.
set -eu
GAME=${1:-}
. "$(dirname "$0")/env.sh"
mkdir -p "$GAME_LOCAL/generated"
chmod 700 "$GAME_LOCAL"
[ -L "$GAME_ROOT/local_assets" ] || ln -s "$GAME_LOCAL" "$GAME_ROOT/local_assets"
[ -x "$CTR_VENV/bin/python" ] || python3 -m venv "$CTR_VENV"
"$CTR_VENV/bin/pip" install -q -r "$CTR_ROOT/requirements.txt"
command -v glslangValidator >/dev/null || echo "missing: glslangValidator (brew install glslang)"
[ -f "$GAME_LOCAL/game/code.bin" ] || echo "game files missing: run common/tools/extract_cia.py"
for project in "$GAME_ROOT/runtime" "$CTR_ROOT/selftest"; do
  [ -f "$project/sdk-location.json" ] ||
    printf '{\n  "sdk": "%s",\n  "python": "%s"\n}\n' "$SYMBIAN_SDK" "$HOME/.venvs/symbian/bin/python3" \
      > "$project/sdk-location.json"
done
