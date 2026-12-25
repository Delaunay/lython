#!/bin/bash
# Packages the WebAssembly bundle (scripts/build_wasm.sh) as <out-dir>/<name>.tar.gz (+ .sha256)
#
#   scripts/ci/package_wasm.sh <wasm-build-dir> <name> [out-dir]     (default out-dir: dist)
#
# The archive holds <name>/:
#   lython.js + lython.wasm          the ES module (createLython, src/wasm/api.cpp)
#   lython-jspi.js + lython-jspi.wasm  the same API, the VM suspended while it waits (JSPI)
#   lython-rvm.js + lython-rvm.wasm  the register VM as a node program (node lython-rvm.js file.py)
#   playground/                      the playground, a static site
#   LICENSE, README.rst, REVISION
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build="$(realpath "$1")"
name="$2"
out="$(realpath -m "${3:-dist}")"

for file in lython.js lython.wasm lython-jspi.js lython-jspi.wasm lython-rvm.js lython-rvm.wasm; do
    if [ ! -f "$build/bin/$file" ]; then
        echo "missing: $build/bin/$file" >&2
        exit 1
    fi
done
if [ ! -f "$build/playground/index.html" ]; then
    echo "missing: $build/playground/index.html" >&2
    exit 1
fi

rm -rf "${out:?}/$name" "$out/$name.tar.gz" "$out/$name.tar.gz.sha256"
mkdir -p "$out/$name"
cp "$build/bin/lython.js" "$build/bin/lython.wasm" "$build/bin/lython-jspi.js" "$build/bin/lython-jspi.wasm" \
   "$build/bin/lython-rvm.js" "$build/bin/lython-rvm.wasm" "$out/$name/"
cp -r "$build/playground" "$out/$name/playground"
cp "$root/LICENSE" "$root/README.rst" "$out/$name/"
git -C "$root" log -1 --format='%H %cI %s' > "$out/$name/REVISION"

tar -C "$out" -czf "$out/$name.tar.gz" "$name"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
rm -rf "${out:?}/$name"

echo "packaged: $out/$name.tar.gz"
