#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Runtime smoke test for the installed Flatpak.

set -euo pipefail

cd "${MESON_SOURCE_ROOT:-.}"
VERSION="$(meson introspect --projectinfo meson.build | python3 -c "import json,sys; print(json.load(sys.stdin)['version'])")"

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
  /usr/bin/yelp --version
  test -s /app/share/help/C/io.github.nuvashalauncher.nuvashalauncher/index.page
  if [ "$1" = es ]; then
    test -s /app/share/locale/es/LC_MESSAGES/nuvashalauncher.mo
    grep -q "xml:lang=\"es\"" /app/share/help/es/io.github.nuvashalauncher.nuvashalauncher/index.page
  fi
  test -w "$XDG_DATA_HOME"
  probe="$XDG_DATA_HOME/.runtime-smoke"
  printf flatpak-runtime > "$probe"
  test "$(cat "$probe")" = flatpak-runtime
  rm -f "$probe"
  ! test -e "$HOME/.local/share/nuvashalauncher/accounts.json"' sh "${1:-}"

echo "PASS Flatpak runtime smoke test"
