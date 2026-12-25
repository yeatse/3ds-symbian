# Paths shared by every script; source it from the repository root. Each value
# can be overridden from the environment.
SM3DL_ROOT=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
: "${SM3DL_LOCAL:=$HOME/Developer/sm3dl-local}"
: "${SM3DL_VENV:=$HOME/.venvs/oot3d}"
: "${SYMBIAN_SDK:=$HOME/symbian-sdk}"
SYMBIAN_CLI=$HOME/.venvs/symbian/bin/symbian
# Desktop EKA2L1. It runs with its own HOME, which holds the RM-807 device, the
# guest drives and the log.
: "${EKA2L1_SRC:=$HOME/Developer/Repo/EKA2L1}"
# melonds-dev with the reloc trap (../oot3d-symbian/eka2l1-patch/0001, 0007, 0008).
: "${EKA2L1_APP:=$EKA2L1_SRC/build/host/bin/EKA2L1.app}"
: "${EKA2L1_HOME:=$SM3DL_LOCAL/desktop}"
: "${EKA2L1_DATA:=$EKA2L1_HOME/Library/Application Support/EKA2L1}"
: "${EKA2L1_CONTROL:=http://127.0.0.1:18768}"
export SM3DL_ROOT SM3DL_LOCAL SM3DL_VENV SYMBIAN_SDK SYMBIAN_CLI
export EKA2L1_SRC EKA2L1_APP EKA2L1_HOME EKA2L1_DATA EKA2L1_CONTROL
export PATH="$SM3DL_ROOT/tools:$SM3DL_VENV/bin:$HOME/.venvs/symbian/bin:$PATH"
