#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Verifies po/POTFILES.in matches all translatable sources, and optionally
# validates every po/*.po catalog with msgfmt --check.

set -euo pipefail

cd "${MESON_SOURCE_ROOT:-.}"

missing=0
while IFS= read -r f; do
  if ! grep -Fxq "$f" po/POTFILES.in; then
    echo "Missing from po/POTFILES.in: $f"
    missing=1
  fi
done < <(find src -name '*.c' | sort)

for f in data/resources/ui/*.ui; do
  if grep -q 'translatable="yes"' "$f" && ! grep -Fxq "$f" po/POTFILES.in; then
    echo "Missing translatable UI file from po/POTFILES.in: $f"
    missing=1
  fi
done

while IFS= read -r line; do
  case "$line" in ""|\#*) continue;; esac
  if [ ! -f "$line" ]; then
    echo "Nonexistent file in po/POTFILES.in: $line"
    missing=1
  fi
done < po/POTFILES.in

if [ "$missing" -ne 0 ]; then
  exit 1
fi
echo "PASS po/POTFILES.in is up to date"

if [ "${1:-}" = "--check-po" ]; then
  while IFS= read -r lang; do
    case "$lang" in ""|\#*) continue;; esac
    msgfmt --check -o /dev/null "po/${lang}.po"
  done < po/LINGUAS
  echo "PASS all PO catalogs validated"
fi
