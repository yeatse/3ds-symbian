# Source from the repository root: . scripts/env.sh
OOT3D_ROOT=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
export OOT3D_ROOT
. "$OOT3D_ROOT/scripts/platform.sh"
export OOT3D_GAME="$OOT3D_LOCAL/game"
export PATH="$OOT3D_ROOT/tools:$OOT3D_VENV/bin:$HOME/.venvs/symbian/bin:$PATH"
