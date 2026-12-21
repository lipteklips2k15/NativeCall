#!/bin/bash
# OutRunners for AmigaOS, built in a Docker container (Git Bash on Windows, Linux, macOS).
#
#   ./build.sh          dist/: OutRunners and its papers
#   ./build.sh test     the port's renderer and sampler against the game's own, on this computer (its gcc)
#   ./build.sh clean
#
# The game's sources (https://github.com/cheviman/outrunners-decomp, at the commit the patch was made for) are
# fetched into build/ the first time. No game data is in them; README.md says how to take it out of your ROM set.

set -e
cd "$(dirname "$0")"
export MSYS_NO_PATHCONV=1
IMAGE=amigadev/crosstools:m68k-amigaos@sha256:d8e88860061b6acdf5262e372e576b494e072a39cea139b333ce571895a01ea4
SOURCES=https://github.com/cheviman/outrunners-decomp
COMMIT=cde9ca595e2a6132908e4245a2844d006d89b06c
GAME=build/outrunners-decomp
READY=build/sources-ready           # what the sources there are: the commit and the patch's checksum
TARGET=${1:-all}

if command -v cygpath >/dev/null; then HERE=$(cygpath -m "$PWD"); else HERE=$PWD; fi
run() { docker run --rm -u "$(id -u):$(id -g)" -v "$HERE:/w" -w /w "$IMAGE" sh -c "$1"; }

fetch() {
    local wanted
    wanted="$COMMIT $(git hash-object patches/outrunners-amiga.patch)"
    [ "$(cat "$READY" 2>/dev/null)" = "$wanted" ] && return
    [ -d "$GAME/.git" ] || git -c core.autocrlf=false clone -c core.autocrlf=false "$SOURCES" "$GAME"
    git -C "$GAME" cat-file -e "$COMMIT" 2>/dev/null || git -C "$GAME" fetch origin "$COMMIT"
    git -C "$GAME" checkout --quiet --force "$COMMIT"
    git -C "$GAME" submodule update --init
    git -C "$GAME" show HEAD:runtime/src/sampler.c > build/sampler_original.c
    git -C "$GAME" apply "$PWD/patches/outrunners-amiga.patch"
    echo "$wanted" > "$READY"
}

case "$TARGET" in
    all)
        fetch
        run "make -j4"
        rm -rf dist && mkdir -p dist
        cp build/OutRunners README.md LICENSE.outrunners-decomp LICENSE.mame dist/
        ls -l dist ;;
    test)
        fetch
        make check ;;
    clean)
        run "make clean"
        rm -rf dist ;;
    *)
        echo "usage: ./build.sh [test|clean]"; exit 1 ;;
esac
