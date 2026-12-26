#!/usr/bin/env bash
# Sets up and builds everything on Linux or macOS. Safe to run again; finished steps are skipped.
#   ./build.sh          install missing packages, download slangc, configure, build
#   ./build.sh --test   ...then run the smoke test
#   ./build.sh --run    ...then start the app (extra arguments are passed to it)
# Set NO_INSTALL=1 to never touch system packages.
set -euo pipefail
cd "$(dirname "$0")"

mode="${1:-}"
case "$mode" in
  ""|--test|--run) ;;
  *) sed -n '2,6s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac

install_linux() {
  local sudo=""
  [ "$(id -u)" -eq 0 ] || sudo="sudo"
  if command -v apt-get >/dev/null; then
    local missing=()
    for package in build-essential cmake ninja-build pkg-config libx11-dev libxext-dev libxrandr-dev \
        libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev \
        wayland-protocols libdecor-0-dev libegl-dev libdbus-1-dev; do
      dpkg-query -W -f='${Status}' "$package" 2>/dev/null | grep -q "ok installed" || missing+=("$package")
    done
    [ ${#missing[@]} -eq 0 ] && return
    echo "Installing: ${missing[*]}"
    $sudo apt-get update
    $sudo apt-get install -y "${missing[@]}"
  elif command -v dnf >/dev/null; then
    $sudo dnf install -y gcc-c++ cmake ninja-build pkgconf-pkg-config libX11-devel libXext-devel \
      libXrandr-devel libXcursor-devel libXfixes-devel libXi-devel libXScrnSaver-devel libXtst-devel \
      libxkbcommon-devel wayland-devel wayland-protocols-devel libdecor-devel mesa-libEGL-devel dbus-devel
  elif command -v pacman >/dev/null; then
    $sudo pacman -S --needed --noconfirm base-devel cmake ninja pkgconf libx11 libxext libxrandr \
      libxcursor libxfixes libxi libxss libxtst libxkbcommon wayland wayland-protocols libdecor \
      libglvnd dbus
  else
    echo "Unknown package manager; see README.md for the libraries SDL needs." >&2
  fi
}

if [ -z "${NO_INSTALL:-}" ]; then
  case "$(uname -s)" in
    Linux) install_linux ;;
    Darwin)
      if ! xcode-select -p >/dev/null 2>&1; then
        xcode-select --install
        echo "Finish the Xcode command line tools installation, then run this again." >&2
        exit 1
      fi
      if ! command -v cmake >/dev/null; then
        command -v brew >/dev/null || { echo "Install CMake 3.24+ (cmake.org or Homebrew), then run this again." >&2; exit 1; }
        brew install cmake ninja
      fi ;;
  esac
fi

if [ -z "${SLANGC_EXECUTABLE:-}" ] && [ ! -x tools/slang/bin/slangc ]; then
  cmake -P cmake/get_slangc.cmake
fi

configure=(-S . -B build "-DSLANGC_EXECUTABLE=${SLANGC_EXECUTABLE:-$PWD/tools/slang/bin/slangc}")
if [ ! -f build/CMakeCache.txt ]; then
  configure+=(-DCMAKE_BUILD_TYPE=Release)
  if command -v ninja >/dev/null; then configure+=(-G Ninja); fi
fi
cmake "${configure[@]}"
cmake --build build --parallel "$(getconf _NPROCESSORS_ONLN)"

case "$mode" in
  --test) ctest --test-dir build --output-on-failure ;;
  --run) shift; exec ./build/shady "$@" ;;
  *) echo "Done. Start it with ./build/shady" ;;
esac
