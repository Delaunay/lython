#!/bin/bash
# Publishes the GitHub Pages site: the gh-pages branch is fetched into <site> (a git worktree of
# this repository), assembled by scripts/ci/assemble_pages.sh, committed and pushed
#
#   scripts/ci/publish_pages.sh <site> [assemble_pages.sh options...]
#
#   PAGES_REMOTE   (default origin)     PAGES_BRANCH   (default gh-pages)
#   PAGES_DRY_RUN=1                     commits but does not push
#
# Runs of master finishing together race on the branch: a rejected push fetches the new head and
# assembles again on top of it (the coverage history keeps the point of every run), up to 5 times.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
site="$(realpath -m "$1")"
shift
remote="${PAGES_REMOTE:-origin}"
branch="${PAGES_BRANCH:-gh-pages}"
revision="$(git -C "$root" rev-parse HEAD)"

for attempt in 1 2 3 4 5; do
    git -C "$root" fetch --depth=1 "$remote" "$branch"
    head="$(git -C "$root" rev-parse FETCH_HEAD)"   # FETCH_HEAD is per worktree
    if [ -e "$site/.git" ]; then
        git -C "$site" checkout -q --detach --force "$head"
        git -C "$site" clean -q -fdx
    else
        git -C "$root" worktree add --force --detach "$site" "$head"
    fi

    "$root/scripts/ci/assemble_pages.sh" "$site" "$@"

    git -C "$site" add -A
    if git -C "$site" diff --cached --quiet; then
        echo "the site did not change"
        exit 0
    fi
    git -C "$site" -c user.name="github-actions[bot]" \
        -c user.email="41898282+github-actions[bot]@users.noreply.github.com" \
        commit -q -m "deploy: $revision"

    if [ "${PAGES_DRY_RUN:-0}" = "1" ]; then
        git -C "$site" show --stat --format='%s' HEAD | tail -5
        echo "dry run: not pushed"
        exit 0
    fi
    if git -C "$site" push "$remote" "HEAD:refs/heads/$branch"; then
        echo "published $revision to $branch"
        exit 0
    fi
    echo "push rejected (attempt $attempt): assembling again on the new $branch"
    sleep $((attempt * 5))
done

echo "could not publish to $branch" >&2
exit 1
