#!/bin/bash
# Release build of the lython CLI for linux, without the LLVM backend (NO_LLVM=1)
#
#   scripts/ci/build_linux.sh [out-dir]        (default: build-release)
#
# conan installs the dependencies of .github/ci/conanfile.txt (libuv included) with the
# conan/release profile into <out-dir>; the binary is <out-dir>/build/Release/bin/lython.
# Needs conan, cmake, ninja and a python with libclang + argklass (lython/header/header.py);
# ccache is used when it is on the PATH.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$(realpath -m "${1:-$root/build-release}")"
build="$out/build/Release"

conan install "$root/.github/ci/conanfile.txt" \
    --output-folder="$out" --build=missing \
    -pr:b "$root/conan/release" -pr:h "$root/conan/release"

launcher=()
if command -v ccache >/dev/null 2>&1; then
    launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

cmake -S "$root" -B "$build" -G Ninja                                  \
    -DCMAKE_TOOLCHAIN_FILE="$build/generators/conan_toolchain.cmake"   \
    -DCMAKE_BUILD_TYPE=Release                                         \
    -DNO_LLVM=1                                                        \
    -DBUILD_TESTING=OFF                                                \
    -DBUILD_BENCHMARKS=OFF                                             \
    -DWITH_COVERAGE=OFF                                                \
    -DLY_FETCH_LIBUV=OFF                                               \
    "${launcher[@]}"

# Only the CLI is shipped; the test suite runs in the tests job
cmake --build "$build" --parallel --target lython

echo "built: $build/bin/lython"
