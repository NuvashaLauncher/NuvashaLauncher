#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Runtime smoke test for the installed Flatpak bundle.

set -euo pipefail

cd "${MESON_SOURCE_ROOT:-.}"
VERSION="$(sed -n "s/^[[:space:]]*version:[[:space:]]*'\([^']*\)'.*/\1/p" meson.build | head -n1)"

if ! command -v flatpak >/dev/null 2>&1; then
  echo "SKIP test-flatpak-runtime: flatpak is unavailable"
  exit 0
fi
if ! flatpak info io.github.nuvashalauncher.nuvashalauncher >/dev/null 2>&1; then
  echo "SKIP test-flatpak-runtime: application is not installed"
  exit 0
fi

version="$(flatpak run io.github.nuvashalauncher.nuvashalauncher --version)"
test "$version" = "Nuvasha Launcher ${VERSION}"
flatpak run io.github.nuvashalauncher.nuvashalauncher --list-instances >/dev/null
if [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
  flatpak run io.github.nuvashalauncher.nuvashalauncher --list-accounts >/dev/null
fi

flatpak run --command=sh io.github.nuvashalauncher.nuvashalauncher -c '
  set -eu
  test -f /app/share/locale/es_AR/LC_MESSAGES/nuvashalauncher.mo
  test -w "$XDG_DATA_HOME"
  probe="$XDG_DATA_HOME/.runtime-smoke"
  printf flatpak-runtime > "$probe"
  test "$(cat "$probe")" = flatpak-runtime
  rm -f "$probe"
  ! test -e "$HOME/.local/share/nuvashalauncher/accounts.json"'

echo "PASS Flatpak runtime smoke test"
