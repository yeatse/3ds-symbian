#!/bin/sh
# Puts the game data on the emulator's E:\sm3dl: code.bin and the analyzer
# outputs are copied, romfs.bin is linked. The runtime creates its own private
# save directory.
set -eu
GAME=sm3dl
. "$(dirname "$0")/../../scripts/env.sh"
drive="$EKA2L1_DATA/data/drives/e/sm3dl"
mkdir -p "$drive"
cp "$GAME_LOCAL/game/code.bin" "$GAME_LOCAL/generated/sm3dl.reloc" \
  "$GAME_LOCAL/generated/sm3dl.patch" "$GAME_LOCAL/generated/mii.romfs" \
  "$GAME_LOCAL"/game/exefs_*.bin "$drive/"
ln -sf "$GAME_LOCAL/game/romfs.bin" "$drive/romfs.bin"
ls -l "$drive"
