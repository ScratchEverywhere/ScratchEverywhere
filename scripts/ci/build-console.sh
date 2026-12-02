#!/bin/sh
set -eu
platform=$1
build=$2
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
if [ -z "${SE_BUILD_COMMIT:-}" ]; then
    git -C "$root" diff --quiet HEAD
    SE_BUILD_COMMIT=$(git -C "$root" rev-parse HEAD)
fi
python3 "$root/scripts/ci/fetch-console-deps.py" --output "$build/inputs"
case "$platform" in
 xbox360) toolchain="$root/cmake/xbox360-toolchain.cmake"; set -- "-DXSDK_ROOT=${XSDK_ROOT:?Set XSDK_ROOT}" "-DXSDK_TOOLCHAIN=${XSDK_TOOLCHAIN:?Set XSDK_TOOLCHAIN}" "-DCMAKE_C_FLAGS_RELEASE=-O3 -DNDEBUG -g" "-DCMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG -g" "-DSE_CUSTOM_EXTENSIONS=OFF" "-DSE_BUNDLE=OFF" ;;
 xbox) toolchain="$root/cmake/xodk-toolchain.cmake"; set -- "-DSE_CUSTOM_EXTENSIONS=ON" "-DSE_BUNDLE=ON" ;;
 *) exit 2 ;;
esac
cmake -S "$root" -B "$build" -G Ninja -C "$build/inputs/settings.cmake" \
 -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
 -DSE_BUILD_COMMIT="${SE_BUILD_COMMIT:-}" -DSE_BUILD_CHANNEL="${SE_BUILD_CHANNEL:-nightly}" \
 -DSE_RENDERER="$platform" -DSE_WINDOWING="$platform" -DSE_AUDIO_ENGINE="$platform" \
 -DSE_AUDIO=ON -DSE_JIT=ON -DSE_DOWNLOAD=ON -DSE_CLOUDVARS=ON \
 -DSE_DECTALK=ON -DSE_MENU=ON -DSE_SVG=ON -DSE_BITMAP=ON \
 -DSE_SMART_TEXTURES=OFF -DSE_XODK_ALLOW_TEST_ENTROPY=OFF "$@"
cmake --build "$build" -j "${JOBS:-2}"
python3 "$root/scripts/ci/package-console.py" --platform "$platform" --build "$build" --output "$build/dist"
