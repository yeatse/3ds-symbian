#!/bin/bash
# Build and verify a runtime-only handset package. Never stage game data here.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
source scripts/env.sh
out=${1:-"$SM3DL_LOCAL/phone-$(date +%Y%m%d-%H%M%S)"}
mkdir -p "$out"
out=$(cd "$out" && pwd)
version=$(python3 -c 'import tomllib
with open("runtime/symbian.toml", "rb") as f:
    print(".".join(map(str, tomllib.load(f)["package"]["version"])))')
file="$out/SM3DL-$version.sisx"
if [[ -e $file ]]; then
  echo "Choose a new output directory, $file already exists" >&2
  exit 1
fi
(cd runtime && symbian app build --project .)
"$(dirname "$(command -v symbian)")/python" tools/phone_heap.py \
  "$root/runtime/.symbian/build/sm3dl.exe" "$out/sm3dl.exe"
symbian package --project runtime --artifact "$out/sm3dl.exe" \
  --output "$out/sdk"
tools/phone_sis.py "$out/sdk/sm3dl.sis" "$file"
