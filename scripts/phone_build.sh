#!/bin/bash
# Build and verify a runtime-only handset package. Never stage game data here.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
source scripts/env.sh
out=${1:-"$OOT3D_LOCAL/phone-$(date +%Y%m%d-%H%M%S)"}
mkdir -p "$out"
out=$(cd "$out" && pwd)
identity="$HOME/.symbian/signing/oot3d-phone"
if [[ ! -e $identity ]]; then
  symbian signing create --identity oot3d-phone --common-name 'OoT3D Local Test'
fi
version=$(python3 -c 'import tomllib
with open("runtime/symbian.toml", "rb") as f:
    print(".".join(map(str, tomllib.load(f)["package"]["version"])))')
file="$out/OoT3D-$version.sisx"
if [[ -e $file ]]; then
  echo "Choose a new output directory, $file already exists" >&2
  exit 1
fi
(cd runtime && symbian app build --project .)
"$(dirname "$(command -v symbian)")/python" tools/phone_heap.py \
  "$root/runtime/.symbian/build/oot3d.exe" "$out/oot3d.exe"
symbian package --project runtime --artifact "$out/oot3d.exe" \
  --output "$out/sdk"
tools/phone_sis.py "$out/sdk/oot3d.sis" "$file" --identity "$identity"
