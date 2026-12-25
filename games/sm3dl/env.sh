# Settings of scripts/env.sh for this game.
GAME_TITLE=SM3DL
GAME_UID=0xE56E3D1A
GAME_PORT=18768

# Waits for the title, for emu.sh smoke.
smoke_play() { sleep "${SMOKE_SECONDS:-45}"; }
