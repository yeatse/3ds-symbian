#!/bin/sh
# Idempotent workspace setup; never touches the game files themselves.
set -eu
. "$(dirname "$0")/env.sh"
root=$OOT3D_ROOT
local_dir=$OOT3D_LOCAL
mkdir -p "$local_dir/generated"
chmod 700 "$local_dir"
[ -L "$root/local_assets" ] || ln -s "$local_dir" "$root/local_assets"
[ -x "$OOT3D_VENV/bin/python" ] || python3 -m venv "$OOT3D_VENV"
"$OOT3D_VENV/bin/pip" install -q -r "$root/requirements.txt"
command -v glslangValidator >/dev/null || echo "missing: glslangValidator (brew install glslang)"
[ -f "$local_dir/game/code.bin" ] || echo "game files missing: run tools/extract_cia.py"
if [ ! -f "$root/runtime/sdk-location.json" ]; then
  printf '{\n  "sdk": "%s",\n  "python": "%s"\n}\n' "$SYMBIAN_SDK" "$HOME/.venvs/symbian/bin/python3" \
    > "$root/runtime/sdk-location.json"
fi
