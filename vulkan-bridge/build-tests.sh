#!/usr/bin/env bash
# Build the applied patched runtime and real isolated Vulkan adapter together.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
R="$(cd "$HERE/.." && pwd)"
BUILD="${GRAPHICS_BUILD_DIR:-$HERE/build}"
cmake -S "$R" -B "$BUILD" \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DPS3RECOMP_TITLE_RUNTIME_DEFS=ON -DPS3RECOMP_BUILD_TESTS=ON \
  -DPS3RECOMP_RSX_VULKAN_BRIDGE=ON -DPS3RECOMP_BUILD_GRAPHICS_TESTS=ON
cmake --build "$BUILD" -j "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
