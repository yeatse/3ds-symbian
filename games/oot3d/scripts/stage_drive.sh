#!/bin/sh
# Puts the game data on the emulator's E:\oot3d: code.bin and the analyzer
# outputs are copied, romfs.bin is linked. The runtime creates its own private
# save directory.
set -eu
. "$(dirname "$0")/env.sh"
drive="$EKA2L1_DATA/data/drives/e/oot3d"
mkdir -p "$drive"
cp "$OOT3D_LOCAL/game/code.bin" "$OOT3D_LOCAL/generated/oot3d.reloc" \
  "$OOT3D_LOCAL/generated/oot3d.patch" "$drive/"
ln -sf "$OOT3D_LOCAL/game/romfs.bin" "$drive/romfs.bin"
ls -l "$drive"
