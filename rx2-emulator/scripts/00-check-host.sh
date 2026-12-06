#!/usr/bin/env bash
# 00-check-host.sh — report what the host has, and print the ONE install command
# needed to run the emulator. Running rbp means running ARM Linux code, which needs
# qemu-user (qemu-arm) inside a Linux environment. On macOS that Linux env is a small
# VM/container. Nothing here installs anything — it only checks and advises.
set -uo pipefail
have(){ command -v "$1" >/dev/null 2>&1 && echo "  [ok]   $1 -> $(command -v "$1")" || echo "  [--]   $1 (missing)"; }

echo "### host check ###"
uname_s="$(uname -s)"; echo "OS: $uname_s  arch: $(uname -m)"
echo "--- container/VM runtimes (one of these runs the Linux+qemu env) ---"
have docker; have colima; have podman; have lima
echo "--- direct qemu (only works natively if host is Linux) ---"
have qemu-arm; have qemu-arm-static; have qemu-system-arm; have proot
echo "--- build/util ---"
have python3; have unzip; have bsdtar

echo
if command -v docker >/dev/null 2>&1; then
  echo ">> Docker found. Build + run with:"
  echo "     cd \"$(cd "$(dirname "$0")/.." && pwd)\" && docker-compose up --build"
  exit 0
fi
if [ "$uname_s" = "Darwin" ]; then
  cat <<'EOF'
>> No container runtime found. Recommended one-time setup on macOS (needs your password):

     # Colima = a tiny Linux VM; Docker CLI drives it. Homebrew installs both.
     /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
     brew install colima docker docker-compose
     colima start --cpu 4 --memory 4

   Then from this folder:
     docker-compose up --build

   (Alternative without Docker: `brew install qemu` and run full-system qemu-system-arm;
    heavier to wire up — the Docker/qemu-user path above is the supported one.)
EOF
else
  echo ">> On Linux, install: qemu-user-static proot gcc-arm-linux-gnueabi python3  (apt/dnf), then ./scripts/20-run.sh"
fi
