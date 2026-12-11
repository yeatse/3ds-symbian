#!/bin/sh
# Moves the development environment between servers. Run on the Mac, which
# needs ssh access to both hosts and a gh login that owns the repository.
#
#   scripts/migrate.sh [--dry-run] SOURCE TARGET   e.g. root@old root@new
#
# Game files, the EKA2L1 data root and the EKA2L1 tree (with its build, for
# incremental rebuilds) stream from SOURCE to TARGET through this machine;
# they never touch GitHub. Everything else is fetched by bootstrap.sh.
set -eu
dry=0
if [ "${1:-}" = --dry-run ]; then dry=1; shift; fi
[ $# -eq 2 ] || { echo "usage: migrate.sh [--dry-run] SOURCE TARGET" >&2; exit 2; }
source_host=$1
target_host=$2
repo=yeatse/oot3d-symbian
paths="root/oot3d-local .local/share/EKA2L1 root/EKA2L1"
step() { printf '\n== %s\n' "$*"; }
run() { if [ $dry = 1 ]; then echo "+ $*"; else "$@"; fi; }

step "Preflight"
ssh "$source_host" 'cd /root/oot3d-symbian &&
  git status --short | grep -q . && echo "warning: uncommitted changes on source" >&2
  git fetch -q origin && [ -n "$(git log --oneline @{u}..)" ] &&
    echo "warning: unpushed commits on source" >&2; true'
need=$(ssh "$source_host" "du -sk $(for p in $paths; do printf '/%s ' "$p"; done) | awk '{s+=\$1} END {print s}'")
free=$(ssh "$target_host" "df -k --output=avail / | tail -1")
arch=$(ssh "$target_host" uname -m)
echo "copy ${need}K, target free ${free}K, target arch $arch"
[ "$arch" = "$(ssh "$source_host" uname -m)" ] ||
  { echo "architecture differs; the EKA2L1 build cannot be reused" >&2; exit 1; }
[ "$free" -gt $((need + 6 * 1024 * 1024)) ] ||
  { echo "target needs at least 6GB beyond the copied data" >&2; [ $dry = 1 ] || exit 1; }

step "Target deploy key and clone"
run ssh "$target_host" 'command -v git >/dev/null && command -v zstd >/dev/null ||
  { apt-get update -q && apt-get install -y -q git zstd; } >/dev/null'
fingerprint=$(gh api meta --jq .ssh_key_fingerprints.SHA256_ED25519)
run ssh "$target_host" "set -e
  mkdir -p /root/.ssh && chmod 700 /root/.ssh
  test -f /root/.ssh/oot3d_deploy ||
    ssh-keygen -q -t ed25519 -N '' -C \"oot3d-symbian@\$(hostname)\" -f /root/.ssh/oot3d_deploy
  grep -q 'Host github-oot3d' /root/.ssh/config 2>/dev/null ||
    printf 'Host github-oot3d\n  HostName github.com\n  User git\n  IdentityFile /root/.ssh/oot3d_deploy\n  IdentitiesOnly yes\n' >> /root/.ssh/config
  chmod 600 /root/.ssh/config
  ssh-keyscan -t ed25519 github.com 2>/dev/null > /tmp/github.key
  ssh-keygen -lf /tmp/github.key | grep -q 'SHA256:$fingerprint' ||
    { echo 'github.com host key mismatch' >&2; exit 1; }
  cat /tmp/github.key >> /root/.ssh/known_hosts && rm /tmp/github.key
  sort -u -o /root/.ssh/known_hosts /root/.ssh/known_hosts"
if [ $dry = 0 ]; then
  key=$(mktemp)
  ssh "$target_host" cat /root/.ssh/oot3d_deploy.pub > "$key"
  title="$(ssh "$target_host" hostname) $(date +%Y-%m-%d)"
  gh repo deploy-key list -R "$repo" | grep -qF "$(cut -d' ' -f2 "$key")" ||
    gh repo deploy-key add "$key" -R "$repo" --allow-write -t "$title"
  rm -f "$key"
fi
run ssh "$target_host" "test -d /root/oot3d-symbian/.git ||
  git clone -q git@github-oot3d:$repo.git /root/oot3d-symbian
  cd /root/oot3d-symbian && git config user.name \"$(git config user.name)\" &&
  git config user.email \"$(git config user.email)\""

step "Stream game files, EKA2L1 data and the EKA2L1 tree"
if [ $dry = 1 ]; then
  echo "+ ssh $source_host tar -C / -cf - $paths | zstd -1 | ssh $target_host 'zstd -d | tar -C / -xf -'"
else
  ssh "$source_host" "tar -C / -cf - $paths | zstd -q -1 -T0" |
    ssh "$target_host" "zstd -q -d | tar -C / -xf - && chmod 700 /root/oot3d-local"
fi

step "Bootstrap"
run ssh "$target_host" 'sh /root/oot3d-symbian/scripts/bootstrap.sh'
echo "done: ssh $target_host, cd /root/oot3d-symbian"
