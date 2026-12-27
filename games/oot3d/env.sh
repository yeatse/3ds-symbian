# Settings of scripts/env.sh for this game.
GAME_TITLE=OoT3D
GAME_UID=0xE56EBA06
GAME_PORT=18767
: "${EKA2L1_HOME:=$HOME/Developer/oot3d-local/m4-phone-1212/desktop}"

# Plays from the title into Link's house on save 1, for emu.sh smoke.
smoke_play() {
  sleep 45
  emu key rsk; sleep 4; emu key rsk; sleep 5          # title, file select
  emu key lsk; sleep 2; emu touch 320 232; sleep 3    # stacked: save 1
  emu touch 319 280; sleep 2; emu key lsk; sleep 60    # start, top only
}
