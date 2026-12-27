#!/bin/sh
# Build OunceKnife (Switch 2 homebrew).
#
#   ./build.sh            build with the local DEVKITPRO (libnx + libounce)
#   ./build.sh docker     build inside the ounce-devkit image (Docker)
#   ./build.sh clean      clean build artefacts
#
# ounce-devkit: https://github.com/ouncebrew/ounce-devkit
set -e
cd "$(dirname "$0")"

mode="${1:-local}"
if [ "$mode" = "docker" ]; then
    shift
    image=ounce-devkit
    if ! docker image inspect "$image" >/dev/null 2>&1; then
        tmp=$(mktemp -d)
        git clone --depth 1 https://github.com/ouncebrew/ounce-devkit "$tmp/ounce-devkit"
        docker build -t "$image" "$tmp/ounce-devkit"
        rm -rf "$tmp"
    fi
    docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/build/OunceKnife" -w /build/OunceKnife \
        "$image" make "$@"
else
    if [ -z "$DEVKITPRO" ]; then
        echo "DEVKITPRO is not set. Use './build.sh docker' or set up libnx + libounce." >&2
        exit 1
    fi
    make "$@"
fi
