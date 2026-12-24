#!/bin/bash
# Assembles the GitHub Pages site in <site> (a checkout of the gh-pages branch), in place
#
#   scripts/ci/assemble_pages.sh <site> [--coverage <report-dir>] [--playground <playground-dir>]
#
# Layout of the site (https://delaunay.github.io/lython/):
#   index.html                        landing page (web/index.html)
#   playground/                       the playground (<wasm-build>/playground)
#   coverage/                         the gcovr report (index.html, coverage.xml, summary.json)
#   coverage.csv, evolution.html,     the coverage history and its badge: kept at the root, where
#   badge.svg, template/badge.svg     they have always been (existing links and README badges)
#
# Without --coverage / --playground the part already on the site is kept (a failed build does not
# remove the last good one). The report used to be at the root: its old files are removed.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
site="$(realpath "$1")"
shift

coverage=""
playground=""
while [ $# -gt 0 ]; do
    case "$1" in
        --coverage)   coverage="$(realpath "$2")"; shift 2 ;;
        --playground) playground="$(realpath "$2")"; shift 2 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

# The report at the root, before it moved to coverage/
rm -f "$site"/index.*.html "$site/index.css" "$site/index.js" "$site/coverage.xml" "$site/summary.json"

if [ -n "$coverage" ]; then
    if [ ! -f "$coverage/coverage.xml" ] || [ ! -f "$coverage/index.html" ]; then
        echo "not a coverage report: $coverage" >&2
        exit 1
    fi
    rm -rf "$site/coverage"
    mkdir -p "$site/coverage"
    cp -r "$coverage/." "$site/coverage/"

    mkdir -p "$site/template"
    [ -f "$site/template/badge.svg" ] || cp "$root/scripts/ci/badge.svg" "$site/template/badge.svg"
    [ -f "$site/coverage.csv" ] || : > "$site/coverage.csv"
    summary=()
    [ -f "$coverage/summary.json" ] && summary=(--summary "$coverage/summary.json")
    python3 "$root/scripts/parse_coverage.py" --report "$coverage/coverage.xml" \
        --csv "$site/coverage.csv" "${summary[@]}" \
        --template "$site/template/badge.svg" --target "$site/badge.svg"
    cp "$root/scripts/evolution.html" "$site/evolution.html"
fi

if [ -n "$playground" ]; then
    if [ ! -f "$playground/index.html" ] || [ ! -f "$playground/lython.wasm" ]; then
        echo "not a playground: $playground" >&2
        exit 1
    fi
    rm -rf "$site/playground"
    cp -r "$playground" "$site/playground"
fi

cp "$root/web/index.html" "$site/index.html"
touch "$site/.nojekyll"
cat > "$site/README.md" <<'MD'
Lython on GitHub Pages
======================

Assembled by scripts/ci/assemble_pages.sh (the `pages` job of .github/workflows/tests.yml).

* Landing page:       https://delaunay.github.io/lython/
* Playground:         https://delaunay.github.io/lython/playground/
* Coverage report:    https://delaunay.github.io/lython/coverage/
* Coverage evolution: https://delaunay.github.io/lython/evolution.html (coverage.csv, badge.svg)
MD
echo "assembled: $site"
