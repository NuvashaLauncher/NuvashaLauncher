#!/bin/sh
# Writes debian/changelog for the version in meson.build, so the
# version is only ever written down in that one file.
# Usage (from the repository root): packaging/debian/make-changelog.sh > debian/changelog
set -eu
VERSION=$(sed -n "s/^[[:space:]]*version:[[:space:]]*'\([^']*\)'.*/\1/p" meson.build | head -n1)
printf "nuvashalauncher (%s-1) unstable; urgency=medium\n\n  * Release Nuvasha Launcher %s.\n\n -- aKpobzwviq <nuvashalauncher@gmail.com>  %s\n" \
  "$VERSION" "$VERSION" "$(date -R)"
