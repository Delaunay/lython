#!/bin/bash
# Packages a linux build of lython as <out-dir>/<name>.tar.gz (+ .sha256)
#
#   scripts/ci/package_linux.sh <lython> <name> [out-dir]     (default out-dir: dist)
#
# The archive holds <name>/lython (stripped), LICENSE, README.rst and REVISION (the commit)
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
lython="$(realpath "$1")"
name="$2"
out="$(realpath -m "${3:-dist}")"

rm -rf "${out:?}/$name" "$out/$name.tar.gz" "$out/$name.tar.gz.sha256"
mkdir -p "$out/$name"
cp "$lython" "$out/$name/lython"
strip "$out/$name/lython"
cp "$root/LICENSE" "$root/README.rst" "$out/$name/"
git -C "$root" log -1 --format='%H %cI %s' > "$out/$name/REVISION"

tar -C "$out" -czf "$out/$name.tar.gz" "$name"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
rm -rf "${out:?}/$name"

# the shared libraries the binary needs on the user's machine
ldd "$lython" || true
echo "packaged: $out/$name.tar.gz"
