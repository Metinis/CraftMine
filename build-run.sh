#!/usr/bin/env bash
# Builds CraftMine and runs it, on macOS and Linux. On Windows use build-run.ps1.
#
# Usage:
#   ./build-run.sh              # Release build, shadow cascades (F6 cascades, F7 hybrid ray tracing, F8 path tracing)
#   ./build-run.sh --hybrid     # start in hybrid ray tracing mode
#   ./build-run.sh --vulkan     # use Vulkan on macOS too (needs the Vulkan SDK; Linux always does)
#   ./build-run.sh --pt         # start in path tracing mode (only with Metal)
#   ./build-run.sh --debug      # Debug build
#   ./build-run.sh --validate   # enable the validation of Metal or Vulkan
#   ./build-run.sh --clean      # wipe the build directory first
#   ./build-run.sh --singleplayer   # skip the menu
#   ./build-run.sh --host       # skip the menu, players on the local network can join
#   ./build-run.sh --name=Bob --server=192.168.1.5   # skip the menu, join a server
#   ./build-run.sh --no-steam   # build without Steam (--steam turns it on again)
#   ./build-run.sh --time=night # time of day: day, noon, sunset, night, midnight, sunrise, 0-24000
#   ./build-run.sh --freeze-time # stop the day/night cycle
# Flags can be combined, e.g. ./build-run.sh --clean --pt --validate
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$ROOT/build"
BUILD_TYPE="RelWithDebInfo"
CMAKE_ARGS=()
GAME_ARGS=()

for arg in "$@"; do
    case "$arg" in
        --vulkan)         export CRAFTMINE_RENDERER=vulkan; CMAKE_ARGS+=(-DCRAFTMINE_VULKAN=ON) ;;
        --pt|--pathtrace) export CRAFTMINE_RENDER_MODE=pathtrace ;;
        --hybrid)         export CRAFTMINE_RENDER_MODE=hybrid ;;
        --debug)          BUILD_TYPE="Debug" ;;
        --validate)       export MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1 CRAFTMINE_VALIDATE=1 ;;
        --steam)          CMAKE_ARGS+=(-DCRAFTMINE_STEAM=ON) ;;
        --no-steam)       CMAKE_ARGS+=(-DCRAFTMINE_STEAM=OFF) ;;
        --name=*|--server=*|--singleplayer|--host|--time=*|--freeze-time) GAME_ARGS+=("$arg") ;;
        --clean)          rm -rf "$BUILD_DIR" ;;
        -h|--help)        sed -n '2,17p' "$0"; exit 0 ;;
        *) echo "Unknown option: $arg (see --help)" >&2; exit 1 ;;
    esac
done

if [[ "$(uname)" == "Darwin" ]]; then
    if ! xcrun -sdk macosx --find metal >/dev/null 2>&1; then
        echo "Metal compiler not found. Install Xcode and the Metal toolchain:" >&2
        echo "  xcodebuild -downloadComponent MetalToolchain" >&2
        exit 1
    fi
    JOBS="$(sysctl -n hw.ncpu)"
else
    JOBS="$(nproc)"
fi

cmake -S "$ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE="$BUILD_TYPE" ${CMAKE_ARGS[@]+"${CMAKE_ARGS[@]}"}
cmake --build "$BUILD_DIR" -j "$JOBS"

# The game saves chunks to ../save relative to its working directory.
mkdir -p "$ROOT/save/chunkData"

# Resource paths are relative ("../resources/..."), so run from the build directory.
cd "$BUILD_DIR"
exec ./CraftMine ${GAME_ARGS[@]+"${GAME_ARGS[@]}"}
