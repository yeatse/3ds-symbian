# Source from the repository root: . scripts/env.sh
OOT3D_ROOT=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
export OOT3D_ROOT
export OOT3D_LOCAL=/root/oot3d-local
export OOT3D_GAME="$OOT3D_LOCAL/game"
export EKA2L1_SRC=/root/EKA2L1
export EKA2L1_CONTROL=http://127.0.0.1:8767
export PATH="$OOT3D_ROOT/tools:/root/.venvs/oot3d/bin:/root/.venvs/symbian/bin:$PATH"
