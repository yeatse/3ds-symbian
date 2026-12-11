#!/bin/sh
# Prepares this host for development. Idempotent; run as root from the clone.
# Game files, EKA2L1 data and the EKA2L1 tree are copied by migrate.sh, not here.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
sdk_version=0.3.3
release=https://github.com/yeatse/symbian-platform/releases/download/v$sdk_version
step() { printf '\n== %s\n' "$*"; }

step "System packages"
export DEBIAN_FRONTEND=noninteractive
apt-get update -q >/dev/null
apt-get install -y -q --no-install-recommends \
  git curl ca-certificates zstd 7zip unzip python3-venv \
  build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-base-private-dev qt6-multimedia-dev qt6-svg-dev \
  qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools \
  libsdl2-dev libasound2-dev libpulse-dev libgtk-3-dev \
  libgl1-mesa-dri mesa-utils xvfb glslang-tools gdb-multiarch >/dev/null

step "Symbian SDK $sdk_version"
if [ ! -f /root/symbian-sdk/sdk.json ]; then
  case "$(uname -m)" in
    x86_64) arch=x86_64 ;;
    aarch64) arch=aarch64 ;;
    *) echo "unsupported architecture $(uname -m)" >&2; exit 1 ;;
  esac
  mkdir -p /root/symbian-sdk
  curl -fsSL "$release/symbian-sdk-$sdk_version-linux-$arch.tar.gz" |
    tar -C /root/symbian-sdk -xzf -
fi
cat /root/symbian-sdk/VERSION

step "symbian CLI with the attached-EKA2L1 runner"
if [ ! -d /root/symbian-platform/.git ]; then
  git clone -q -b eka2l1-attached \
    https://github.com/yeatse/symbian-platform.git /root/symbian-platform
fi
[ -x /root/.venvs/symbian/bin/python ] || python3 -m venv /root/.venvs/symbian
venv=/root/.venvs/symbian
if ! "$venv/bin/pip" show symbian-platform 2>/dev/null |
    grep -qx "Version: $sdk_version"; then
  py=$("$venv/bin/python" -c 'import sys; print(f"cp{sys.version_info[0]}{sys.version_info[1]}")')
  case "$(uname -m)" in
    x86_64) platform=manylinux_2_27_x86_64.manylinux_2_28_x86_64 ;;
    aarch64) platform=manylinux_2_26_aarch64.manylinux_2_28_aarch64 ;;
  esac
  "$venv/bin/pip" install -q \
    "$release/symbian_platform-$sdk_version-$py-$py-$platform.whl"
fi
site=$("$venv/bin/python" -c 'import symbian, os; print(os.path.dirname(symbian.__file__))')
for file in attached.py configuration.py launch.py; do
  cp /root/symbian-platform/symbian/emulator/$file "$site/emulator/$file"
done
mkdir -p /root/.symbian/config
printf '{"manifest": "/root/symbian-sdk/sdk.json"}\n' \
  > /root/.symbian/config/active-sdk.json
[ -f /root/.symbian/config/emulator.json ] ||
  printf '{\n  "control": "http://127.0.0.1:8767"\n}\n' \
    > /root/.symbian/config/emulator.json

step "Workspace"
sh "$root/scripts/setup.sh"

step "EKA2L1"
if [ -x /root/EKA2L1/build/bin/eka2l1_qt ] &&
    [ -d /.local/share/EKA2L1/data ]; then
  if ! curl -sf http://127.0.0.1:8767/v1/status >/dev/null; then
    sh "$root/scripts/eka2l1_restart.sh"
  fi
  curl -sf http://127.0.0.1:8767/v1/status | head -c 200
  echo
else
  echo "EKA2L1 build or data missing; see docs/migration.md" >&2
fi

step "Checks"
. "$root/scripts/env.sh"
(cd "$root" && pytest -q tests | tail -1)
(cd "$root/runtime" && symbian app build --project . --output-format json |
  tail -c 80)
echo
