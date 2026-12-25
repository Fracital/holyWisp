#!/bin/sh
set -eu

JOBS="${HOLYWISP_BUILD_JOBS:-$(nproc)}"
CCACHE="$(command -v ccache || true)"

if [ -n "$CCACHE" ]; then
  cmake -S . -B build-ci -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DHW_LTO=OFF -DHW_LTO_JOBS="${JOBS}" \
    -DCMAKE_C_COMPILER_LAUNCHER="${CCACHE}" \
    -DCMAKE_CXX_COMPILER_LAUNCHER="${CCACHE}"
  cmake --build build-ci -j "${JOBS}"
  cmake -S . -B build-ci-no-ssl -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DHW_BUILD_TESTS=OFF -DHW_LTO=OFF -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON \
    -DCMAKE_C_COMPILER_LAUNCHER="${CCACHE}" \
    -DCMAKE_CXX_COMPILER_LAUNCHER="${CCACHE}"
  cmake --build build-ci-no-ssl -j "${JOBS}"
else
  cmake -S . -B build-ci -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DHW_LTO=OFF -DHW_LTO_JOBS="${JOBS}"
  cmake --build build-ci -j "${JOBS}"
  cmake -S . -B build-ci-no-ssl -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DHW_BUILD_TESTS=OFF -DHW_LTO=OFF -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON
  cmake --build build-ci-no-ssl -j "${JOBS}"
fi
