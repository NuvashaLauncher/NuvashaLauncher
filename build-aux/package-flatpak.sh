#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail
app=io.github.nuvashalauncher.nuvashalauncher
arch=$(flatpak --default-arch)
mkdir -p dist repo-bundles

# The signed remote needs both refs. Keep them out of GitHub's standalone assets.
flatpak build-bundle flatpak-repo "repo-bundles/app-$arch.flatpak" "$app" stable
flatpak build-bundle --runtime flatpak-repo "repo-bundles/locale-$arch.flatpak" "$app.Locale" stable

# Re-export the same finished tree with the translations inside the app.
# A standalone install has no remote from which to fetch the Locale extension.
awk -v locale="[Extension $app.Locale]" '
  /^\[/ { skip = ($0 == locale) }
  /^built-extensions=/ { next }
  !skip
' flatpak-build/metadata > flatpak-build/metadata.standalone
flatpak build-export --metadata=metadata.standalone --exclude='/lib/debug/*' \
  standalone-repo flatpak-build stable
flatpak build-bundle standalone-repo "dist/nuvashalauncher-$arch.flatpak" "$app" stable
