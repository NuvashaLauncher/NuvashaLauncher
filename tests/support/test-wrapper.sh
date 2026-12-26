#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Per-test isolated XDG/HOME sandbox and optional headless display wrapper for
# `meson test`. Parallelism, timeouts, retries, and reporting are handled by
# Meson itself.

set -euo pipefail

HEADLESS=0
if [ "${1:-}" = "--headless" ]; then
  HEADLESS=1
  shift
fi

SCHEMA_DIR="$1"
BIN="$2"
shift 2

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nuvasha-test-XXXXXX")"
DISPLAY_PID=""

cleanup() {
  if [ -n "$DISPLAY_PID" ]; then
    kill "$DISPLAY_PID" 2>/dev/null || true
    wait "$DISPLAY_PID" 2>/dev/null || true
  fi
  rm -rf "$WORK"
}
trap cleanup EXIT

mkdir -p "$WORK/config" "$WORK/data" "$WORK/cache" "$WORK/state" "$WORK/runtime"
chmod 700 "$WORK/runtime"

export NUVASHALAUNCHER_TEST_SECRET_STORE=1
export NUVASHALAUNCHER_TEST_SECRET_STORE_FILE="$WORK/secrets.json"
export NUVASHALAUNCHER_TEST_FAST_TIMERS=1
export NUVASHALAUNCHER_TEST_OFFLINE=1
export TMPDIR="$WORK"
export XDG_CONFIG_HOME="$WORK/config"
export XDG_DATA_HOME="$WORK/data"
export XDG_CACHE_HOME="$WORK/cache"
export XDG_STATE_HOME="$WORK/state"
export XDG_RUNTIME_DIR="$WORK/runtime"
export GSETTINGS_SCHEMA_DIR="$SCHEMA_DIR"
export GSETTINGS_BACKEND=memory
export GTK_A11Y=none

unset DISPLAY WAYLAND_DISPLAY BROADWAY_DISPLAY GDK_BACKEND

if [ "$HEADLESS" = "1" ]; then
  if command -v gtk4-broadwayd >/dev/null 2>&1; then
    DISP_NUM=$((100 + ($$ % 50000)))
    gtk4-broadwayd -u "$WORK/runtime/http.sock" ":$DISP_NUM" >/dev/null 2>&1 &
    DISPLAY_PID=$!
    for _ in $(seq 1 200); do
      if ! kill -0 "$DISPLAY_PID" 2>/dev/null; then
        DISPLAY_PID=""
        break
      fi
      if compgen -G "$WORK/runtime/broadway*.socket" >/dev/null; then
        export GDK_BACKEND=broadway
        export BROADWAY_DISPLAY=":$DISP_NUM"
        break
      fi
      sleep 0.01
    done
  elif command -v weston >/dev/null 2>&1; then
    SOCK="wayland-nuvasha-$$"
    weston --backend=headless "--socket=$SOCK" --idle-time=0 >/dev/null 2>&1 &
    DISPLAY_PID=$!
    for _ in $(seq 1 200); do
      if [ -S "$WORK/runtime/$SOCK" ]; then
        export GDK_BACKEND=wayland
        export WAYLAND_DISPLAY="$WORK/runtime/$SOCK"
        export GSK_RENDERER=cairo
        break
      fi
      sleep 0.02
    done
  fi
fi

"$BIN" "$@"
