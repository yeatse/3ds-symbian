#!/bin/bash
# Builds and verifies the handset package: phone_build.sh GAME [NEW_DIR]. It
# holds the runtime only. Never stage game data here.
set -euo pipefail
umask 077
GAME=${1:-}
source "$(dirname "$0")/env.sh"
out=${2:-"$GAME_LOCAL/phone-$(date +%Y%m%d-%H%M%S)"}
mkdir -p "$out"
out=$(cd "$out" && pwd)
cd "$GAME_ROOT"
version=$(python3 -c 'import tomllib
with open("runtime/symbian.toml", "rb") as f:
    print(".".join(map(str, tomllib.load(f)["package"]["version"])))')
file="$out/$GAME_TITLE-$version.sisx"
if [[ -e $file ]]; then
  echo "Choose a new output directory, $file already exists" >&2
  exit 1
fi
(cd runtime && symbian app build --project .)
"$(dirname "$(command -v symbian)")/python" "$CTR_ROOT/common/tools/phone_heap.py" \
  "runtime/.symbian/build/$GAME.exe" "$out/$GAME.exe"
cp "runtime/.symbian/build/$GAME.elf" "$out/"
symbian package --project runtime --artifact "$out/$GAME.exe" \
  --output "$out/sdk"
"$CTR_ROOT/common/tools/phone_sis.py" --uid "$GAME_UID" "$out/sdk/$GAME.sis" "$file"
