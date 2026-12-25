#!/bin/bash
# Packages a linux build of lython as <out-dir>/<name>.tar.gz (+ .sha256)
#
#   scripts/ci/package_linux.sh <lython> <name> [out-dir]     (default out-dir: dist)
#
# The archive holds <name>/lython (stripped), its python standard library <name>/lib (found next
# to the executable, docs/stdlib.rst), LICENSE, README.rst and REVISION (the commit)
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
(cd "$root" && find lib -name '*.py' -not -path '*/__pycache__/*' -print0 |
    xargs -0 -I{} install -D -m 644 {} "$out/$name/{}")

# the packaged binary runs its own library (LYTHONHOME unset: lib/ next to the executable)
probe="$(mktemp --suffix .py)"
echo 'import json, abc; print(json.__file__); print(json.dumps([1]))' > "$probe"
found=$(env -u LYTHONHOME "$out/$name/lython" rvm --file "$probe")
rm -f "$probe"
if [ "$found" != "$(printf '%s\n%s' "$out/$name/lib/json/__init__.py" "[1]")" ]; then
    echo "the packaged lython does not find its library: $found" >&2
    exit 1
fi
git -C "$root" log -1 --format='%H %cI %s' > "$out/$name/REVISION"

tar -C "$out" -czf "$out/$name.tar.gz" "$name"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
rm -rf "${out:?}/$name"

# the shared libraries the binary needs on the user's machine
ldd "$lython" || true
echo "packaged: $out/$name.tar.gz"
