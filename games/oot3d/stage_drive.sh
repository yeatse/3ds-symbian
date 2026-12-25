#!/bin/sh
# Puts the game data on the emulator's E:\oot3d: code.bin and the analyzer
# outputs are copied, romfs.bin is linked. The runtime creates its own private
# save directory.
set -eu
GAME=oot3d
. "$(dirname "$0")/../../scripts/env.sh"
drive="$EKA2L1_DATA/data/drives/e/oot3d"
mkdir -p "$drive"
cp "$GAME_LOCAL/game/code.bin" "$GAME_LOCAL/generated/oot3d.reloc" \
  "$GAME_LOCAL/generated/oot3d.patch" "$drive/"
ln -sf "$GAME_LOCAL/game/romfs.bin" "$drive/romfs.bin"
ls -l "$drive"
