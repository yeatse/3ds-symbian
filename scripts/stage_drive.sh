#!/bin/sh
# Puts the game data on the emulator's E:\oot3d: code.bin and the analyzer
# outputs are copied, romfs.bin is linked (the iOS simulator app reads host
# paths). Keep config.ini. The runtime owns the private save directory.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/platform.sh"
drive="$(eka2l1_data)/drives/e/oot3d"
mkdir -p "$drive"
cp "$OOT3D_LOCAL/game/code.bin" "$OOT3D_LOCAL/generated/oot3d.reloc" \
  "$OOT3D_LOCAL/generated/oot3d.patch" "$drive/"
ln -sf "$OOT3D_LOCAL/game/romfs.bin" "$drive/romfs.bin"
[ -f "$drive/config.ini" ] || printf 'dump_shaders=0\n' > "$drive/config.ini"
ls -l "$drive"
