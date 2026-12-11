#!/bin/sh
# Idempotent workspace setup; never touches the game files themselves.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
local_dir=/root/oot3d-local
mkdir -p "$local_dir/generated"
chmod 700 "$local_dir"
[ -L "$root/local_assets" ] || ln -s "$local_dir" "$root/local_assets"
[ -x /root/.venvs/oot3d/bin/python ] || python3 -m venv /root/.venvs/oot3d
/root/.venvs/oot3d/bin/pip install -q -r "$root/requirements.txt"
for tool in glslangValidator gdb-multiarch; do
  command -v "$tool" >/dev/null || echo "missing: $tool (apt install glslang-tools gdb-multiarch)"
done
[ -f "$local_dir/game/code.bin" ] || echo "game files missing: run tools/extract_cia.py"
if [ ! -f "$root/runtime/sdk-location.json" ]; then
  printf '{\n  "sdk": "/root/symbian-sdk",\n  "python": "/root/.venvs/symbian/bin/python3"\n}\n' \
    > "$root/runtime/sdk-location.json"
fi
