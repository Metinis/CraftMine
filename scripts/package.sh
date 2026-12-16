#!/usr/bin/env bash
# Packs a built game for players, as the release workflow attaches it to a GitHub release:
#   macOS:   CraftMine-macos.zip     (CraftMine.app)
#   Linux:   CraftMine-linux.tar.gz  (CraftMine/ with the game, its libraries, shaders and resources)
#   Windows: CraftMine-windows.zip   (the same as Linux; run with bash, e.g. Git Bash)
# The names are what the in-game updater looks for (src/Update/Updater.cpp).
#
# Usage: scripts/package.sh <build folder> <version, e.g. v1.2> <output folder>
# Build first with: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCRAFTMINE_RELEASE=ON -DCRAFTMINE_VERSION=v1.2
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$(cd "$1" && pwd)"
VERSION="$2"
mkdir -p "$3"
OUT="$(cd "$3" && pwd)"
STAGE="$OUT/stage"
rm -rf "$STAGE"
mkdir -p "$STAGE"

case "$(uname -s)" in
    Darwin)
        APP="$STAGE/CraftMine.app"
        mkdir -p "$APP/Contents/MacOS"
        cp "$BUILD/CraftMine" "$BUILD/shaders.metallib" "$APP/Contents/MacOS/"
        for library in libsteam_api.dylib libMoltenVK.dylib; do
            [ -f "$BUILD/$library" ] && cp "$BUILD/$library" "$APP/Contents/MacOS/"
        done
        [ -d "$BUILD/shaders" ] && [ -n "$(ls -A "$BUILD/shaders")" ] && cp -R "$BUILD/shaders" "$APP/Contents/MacOS/"
        # Found as ../resources from Contents/MacOS (src/Paths.cpp).
        cp -R "$ROOT/resources" "$APP/Contents/resources"
        sed "s/@VERSION@/${VERSION#v}/g" "$ROOT/cmake/Info.plist.in" > "$APP/Contents/Info.plist"
        # Without an Apple developer account: ad hoc signed, so that Apple silicon runs it.
        codesign --force --deep --sign - "$APP"
        rm -f "$OUT/CraftMine-macos.zip"
        ditto -c -k --keepParent "$APP" "$OUT/CraftMine-macos.zip"
        echo "$OUT/CraftMine-macos.zip"
        ;;
    Linux|MINGW*|MSYS*|CYGWIN*)
        GAME="$STAGE/CraftMine"
        mkdir -p "$GAME"
        if [ -f "$BUILD/CraftMine.exe" ]; then
            cp "$BUILD/CraftMine.exe" "$GAME/"
            [ -f "$BUILD/steam_api64.dll" ] && cp "$BUILD/steam_api64.dll" "$GAME/"
        else
            cp "$BUILD/CraftMine" "$GAME/"
            [ -f "$BUILD/libsteam_api.so" ] && cp "$BUILD/libsteam_api.so" "$GAME/"
        fi
        cp -R "$BUILD/shaders" "$GAME/shaders"
        cp -R "$ROOT/resources" "$GAME/resources"
        if [ -f "$GAME/CraftMine.exe" ]; then
            rm -f "$OUT/CraftMine-windows.zip"
            (cd "$STAGE" && 7z a -tzip "$OUT/CraftMine-windows.zip" CraftMine > /dev/null)
            echo "$OUT/CraftMine-windows.zip"
        else
            tar -czf "$OUT/CraftMine-linux.tar.gz" -C "$STAGE" CraftMine
            echo "$OUT/CraftMine-linux.tar.gz"
        fi
        ;;
    *)
        echo "Unknown system $(uname -s)" >&2
        exit 1
        ;;
esac
rm -rf "$STAGE"
