#!/bin/sh
# Puts the game data on the emulator's E:\sm3dl: code.bin and the analyzer
# outputs are copied, romfs.bin is linked. The runtime creates its own private
# save directory.
set -eu
. "$(dirname "$0")/env.sh"
drive="$EKA2L1_DATA/data/drives/e/sm3dl"
mkdir -p "$drive"
cp "$SM3DL_LOCAL/game/code.bin" "$SM3DL_LOCAL/generated/sm3dl.reloc" \
  "$SM3DL_LOCAL/generated/sm3dl.patch" "$SM3DL_LOCAL/generated/mii.romfs" \
  "$SM3DL_LOCAL"/game/exefs_*.bin "$drive/"
ln -sf "$SM3DL_LOCAL/game/romfs.bin" "$drive/romfs.bin"
ls -l "$drive"
