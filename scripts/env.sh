# Paths shared by every script. Source it with GAME set to a directory of
# games/; games/$GAME/env.sh says what differs. Each value can be overridden
# from the environment.
CTR_ROOT=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
GAME_ROOT=$CTR_ROOT/games/$GAME
if [ ! -f "$GAME_ROOT/env.sh" ]; then
  echo "usage: $(basename "$0") GAME ..., GAME one of: $(ls "$CTR_ROOT/games" | xargs)" >&2
  exit 2
fi
. "$GAME_ROOT/env.sh"
# What the game's files are and what comes from them. Never in the repository.
: "${GAME_LOCAL:=$HOME/Developer/$GAME-local}"
: "${CTR_VENV:=$HOME/.venvs/oot3d}"
: "${SYMBIAN_SDK:=$HOME/symbian-sdk}"
SYMBIAN_CLI=$HOME/.venvs/symbian/bin/symbian
# Desktop EKA2L1. Each game has one with its own HOME, which holds the RM-807
# device, the guest drives and the log.
: "${EKA2L1_SRC:=$HOME/Developer/Repo/EKA2L1}"
: "${EKA2L1_APP:=$EKA2L1_SRC/build/host/bin/EKA2L1.app}"
: "${EKA2L1_HOME:=$GAME_LOCAL/desktop}"
: "${EKA2L1_DATA:=$EKA2L1_HOME/Library/Application Support/EKA2L1}"
: "${EKA2L1_CONTROL:=http://127.0.0.1:$GAME_PORT}"
export GAME GAME_ROOT GAME_LOCAL GAME_UID CTR_ROOT CTR_VENV SYMBIAN_SDK SYMBIAN_CLI
export EKA2L1_SRC EKA2L1_APP EKA2L1_HOME EKA2L1_DATA EKA2L1_CONTROL
export PATH="$CTR_ROOT/common/tools:$CTR_VENV/bin:$HOME/.venvs/symbian/bin:$PATH"
