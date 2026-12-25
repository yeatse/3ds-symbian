# Paths shared by every script; source it from the repository root. Each value
# can be overridden from the environment.
OOT3D_ROOT=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
: "${OOT3D_LOCAL:=$HOME/Developer/oot3d-local}"
: "${OOT3D_VENV:=$HOME/.venvs/oot3d}"
: "${SYMBIAN_SDK:=$HOME/symbian-sdk}"
SYMBIAN_CLI=$HOME/.venvs/symbian/bin/symbian
# Desktop EKA2L1. It runs with its own HOME, which holds the RM-807 device, the
# guest drives and the log.
: "${EKA2L1_SRC:=$HOME/Developer/Repo/EKA2L1}"
: "${EKA2L1_HOME:=$OOT3D_LOCAL/m4-phone-1212/desktop}"
: "${EKA2L1_DATA:=$EKA2L1_HOME/Library/Application Support/EKA2L1}"
: "${EKA2L1_CONTROL:=http://127.0.0.1:18767}"
export OOT3D_ROOT OOT3D_LOCAL OOT3D_VENV SYMBIAN_SDK SYMBIAN_CLI
export EKA2L1_SRC EKA2L1_HOME EKA2L1_DATA EKA2L1_CONTROL
export PATH="$OOT3D_ROOT/tools:$OOT3D_VENV/bin:$HOME/.venvs/symbian/bin:$PATH"
