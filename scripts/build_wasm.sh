#!/bin/bash
# Builds the WebAssembly bundle of lython (compiler + register VM) with emscripten
#
#   scripts/build_wasm.sh [build-dir]          (default: build-wasm)
#
#   EMSDK=/path/to/emsdk   the emsdk to use when emcc is not on the PATH
#                          (git clone https://github.com/emscripten-core/emsdk &&
#                           ./emsdk install 3.1.74 && ./emsdk activate 3.1.74)
#   LY_WASM_TEST=1         runs the wasm tests (ctest, needs node: the emsdk has one)
#   LY_CCACHE=0            does not use ccache (used when it is on the PATH)
#
# Outputs, in <build-dir>/bin:
#   lython.js + lython.wasm          the ES module of the playground (web/playground), the waits
#                                    of the programs block
#   lython-jspi.js + lython-jspi.wasm  the same with JSPI: the VM is suspended while it waits
#                                    (the playground loads it when the browser has JSPI)
#   lython-rvm.js + lython-rvm.wasm  the register VM as a node program (tests)
# and <build-dir>/playground: the playground page with the bundle, a static site
#   python3 -m http.server -d <build-dir>/playground
#
# The build needs python with libclang and argklass (lython/header/header.py generates the
# AST metadata): a venv is made in the build dir when the python on the PATH does not have them.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$(realpath -m "${1:-$root/build-wasm}")"

if ! command -v emcc >/dev/null 2>&1; then
    if [ -n "${EMSDK:-}" ] && [ -f "$EMSDK/emsdk_env.sh" ]; then
        # shellcheck disable=SC1091
        source "$EMSDK/emsdk_env.sh" >/dev/null 2>&1
    else
        echo "emcc not found: put it on the PATH or set EMSDK" >&2
        exit 1
    fi
fi

mkdir -p "$build"

python="${PYTHON:-python3}"
if ! "$python" -c "import clang.cindex, argklass" >/dev/null 2>&1; then
    if [ ! -x "$build/venv/bin/python" ]; then
        python3 -m venv "$build/venv"
        "$build/venv/bin/pip" install -q libclang==18.1.1 argklass
    fi
    python="$build/venv/bin/python"
fi

launcher=()
if [ "${LY_CCACHE:-1}" = "1" ] && command -v ccache >/dev/null 2>&1; then
    launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

emcmake cmake -S "$root" -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DNO_LLVM=1 \
    -DPython_EXECUTABLE="$python" \
    "${launcher[@]}"

# LY_JOBS caps the parallel compiles (emcc/clang use a lot of memory per file)
cmake --build "$build" -j "${LY_JOBS:-3}"

if [ "${LY_WASM_TEST:-0}" = "1" ]; then
    ctest --test-dir "$build" --output-on-failure
fi

echo "built: $build/bin"
