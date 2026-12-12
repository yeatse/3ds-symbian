# Host defaults, sourced by the other scripts. Linux is the evoxt server with
# its resident Qt EKA2L1; macOS is the Mac with the EKA2L1 iOS simulator app.
# Every value can be overridden from the environment.
case "$(uname -s)" in
  Darwin)
    : "${OOT3D_LOCAL:=$HOME/Developer/oot3d-local}"
    : "${EKA2L1_SRC:=$HOME/Developer/Repo/EKA2L1}"
    : "${EKA2L1_CONTROL_PORT:=8765}"
    eka2l1_data() {
      echo "$(xcrun simctl get_app_container booted com.eka2l1.emulator data)/Documents/data"
    }
    eka2l1_log() { echo "$(eka2l1_data)/EKA2L1.log"; }
    ;;
  *)
    : "${OOT3D_LOCAL:=/root/oot3d-local}"
    : "${EKA2L1_SRC:=/root/EKA2L1}"
    : "${EKA2L1_CONTROL_PORT:=8767}"
    eka2l1_data() { echo /.local/share/EKA2L1/data; }
    eka2l1_log() { echo /.local/share/EKA2L1/EKA2L1.log; }
    ;;
esac
: "${EKA2L1_CONTROL:=http://127.0.0.1:$EKA2L1_CONTROL_PORT}"
: "${SYMBIAN_SDK:=$HOME/symbian-sdk}"
SYMBIAN_CLI=$HOME/.venvs/symbian/bin/symbian
OOT3D_VENV=$HOME/.venvs/oot3d
export OOT3D_LOCAL EKA2L1_SRC EKA2L1_CONTROL_PORT EKA2L1_CONTROL SYMBIAN_SDK
