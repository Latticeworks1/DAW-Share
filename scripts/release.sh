#!/usr/bin/env bash
# Publishes an update: scripts/release.sh 0.5.4
# Sets the version, commits, tags and pushes. GitHub builds and tests every platform and publishes the release only if
# all of them pass; installed copies from 0.5.3 on then offer it.
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION="${1:-}"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "usage: scripts/release.sh <x.y.z>" >&2; exit 1; }
[ -z "$(git status --porcelain)" ] || { echo "commit your changes first" >&2; exit 1; }
git fetch --quiet --tags origin
[ -z "$(git tag -l "v$VERSION")" ] || { echo "v$VERSION already exists" >&2; exit 1; }
git merge-base --is-ancestor origin/master HEAD || { echo "origin/master has commits that are not here" >&2; exit 1; }
LATEST=$(git tag -l 'v*' | sed 's/^v//' | sort -V | tail -1)
[ "$(printf '%s\n%s\n' "$LATEST" "$VERSION" | sort -V | tail -1)" = "$VERSION" ] || { echo "$VERSION is not newer than $LATEST" >&2; exit 1; }

sed -i.bak -E "s/(project\(DawShare VERSION )[0-9.]+/\1$VERSION/" CMakeLists.txt && rm CMakeLists.txt.bak
git diff --quiet || git commit -am "chore: set version $VERSION"
git tag "v$VERSION"
git push --atomic origin HEAD:master "v$VERSION"
echo "Building: https://github.com/Latticeworks1/DAW-Share/actions"
