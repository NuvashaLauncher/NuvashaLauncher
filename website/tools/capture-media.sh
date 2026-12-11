#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Generate identical light & dark screenshots and showcase videos from the
# live Nuvasha Launcher GTK 4 UI using build/nuvasha-capture-media.

set -euo pipefail

MODE="${1:-all}"
FPS="${CAPTURE_FPS:-30}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="$ROOT/build/nuvasha-capture-media"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nuvasha-media-XXXXXX")"
BROADWAY_PID=""

cleanup() {
  if [ -n "$BROADWAY_PID" ]; then
    kill "$BROADWAY_PID" 2>/dev/null || true
    wait "$BROADWAY_PID" 2>/dev/null || true
  fi
  rm -rf "$WORK"
}
trap cleanup EXIT

if [ ! -x "$BIN" ]; then
  echo "error: $BIN not found; run 'make build/nuvasha-capture-media' first." >&2
  exit 1
fi

start_display() {
  if [ "${CAPTURE_USE_HOST_DISPLAY:-0}" = "1" ]; then
    return
  fi
  if command -v gtk4-broadwayd >/dev/null 2>&1; then
    local disp_num=$((10 + ($$ % 80)))
    gtk4-broadwayd ":$disp_num" >/dev/null 2>&1 &
    BROADWAY_PID=$!
    sleep 0.4
    export GDK_BACKEND=broadway
    export BROADWAY_DISPLAY=":$disp_num"
    unset WAYLAND_DISPLAY DISPLAY
  fi
}

png_to_webp() {
  local src="$1" dst="$2"
  if command -v cwebp >/dev/null 2>&1; then
    cwebp -quiet -q 90 "$src" -o "$dst"
  elif command -v magick >/dev/null 2>&1; then
    magick "$src" -quality 90 "$dst"
  elif command -v convert >/dev/null 2>&1; then
    convert "$src" -quality 90 "$dst"
  else
    echo "error: need 'cwebp' or ImageMagick 'magick'/'convert' to produce $dst" >&2
    exit 1
  fi
}

encode_mp4() {
  local frames_dir="$1" dst="$2"
  if command -v ffmpeg >/dev/null 2>&1; then
    if ffmpeg -encoders 2>/dev/null | grep -q libx264; then
      ffmpeg -y -loglevel error \
        -framerate "$FPS" -i "$frames_dir/frame-%06d.ppm" \
        -c:v libx264 -profile:v main -level:v 4.1 -pix_fmt yuv420p -crf 20 -tune stillimage -preset faster -movflags +faststart \
        "$dst"
    else
      ffmpeg -y -loglevel error \
        -framerate "$FPS" -i "$frames_dir/frame-%06d.ppm" \
        -c:v libopenh264 -b:v 3500k -pix_fmt yuv420p -movflags +faststart \
        "$dst"
    fi
  elif command -v gst-launch-1.0 >/dev/null 2>&1; then
    gst-launch-1.0 -q \
      multifilesrc location="$frames_dir/frame-%06d.png" index=1 \
        caps="image/png,framerate=${FPS}/1" \
      ! pngdec ! videoconvert ! "video/x-raw,format=I420,colorimetry=bt709" \
      ! openh264enc bitrate=3500000 complexity=low gop-size=30 \
      ! h264parse ! mp4mux faststart=true \
      ! filesink location="$dst"
  else
    echo "error: need 'ffmpeg' or 'gst-launch-1.0' (with openh264enc + mp4mux) to encode $dst" >&2
    exit 1
  fi
}

fetch_demo_skins() {
  local dir="$WORK/assets"
  local skins="$dir/skins"
  mkdir -p "$skins"

  # Official Mojang textures + iconic Minecraft player skins, saved under their
  # SHA-256 hash filenames matching Nuvasha Launcher's skin library format.
  local -a urls=(
    "https://textures.minecraft.net/texture/1a4af718455d4aab528e7a61f86fa25e6a369d1768dcb13f7df319a713eb810b"
    "https://textures.minecraft.net/texture/a3bd16079f764cd541e072e888fe43885e711f98658323db0f9a6045da91ee7a"
    "https://textures.minecraft.net/texture/6c160fbd16adbc4bff2409e70180d911002aebcfa811eb6ec3d1040761aea6dd"
    "https://mc-heads.net/skin/Notch"
    "https://mc-heads.net/skin/jeb_"
  )

  SKIN_ARGS=()
  local idx=0
  local downloaded=0
  for u in "${urls[@]}"; do
    local hash
    hash="$(printf '%s' "$u" | sha256sum | awk '{print $1}')"
    local dst="$skins/${hash}.png"
    if curl -fsSL --max-time 15 "$u" -o "$dst" 2>/dev/null; then
      downloaded=$((downloaded + 1))
      if [ "$idx" -eq 0 ]; then
        STEVE_PNG="$dst"
      fi
    else
      rm -f "$dst"
    fi
    idx=$((idx + 1))
  done

  if [ "$downloaded" -gt 0 ]; then
    SKIN_ARGS+=(--skins-dir="$skins")
    if [ -n "${STEVE_PNG:-}" ]; then
      SKIN_ARGS+=(--steve="$STEVE_PNG")
    fi
  fi

  local cape_dst="$dir/builders-cape.png"
  if curl -fsSL --max-time 15 \
       "https://textures.minecraft.net/texture/2c579968c64c1719740fd8c2a451461879b238002574fce48f7d1a7c36a1c7d4" \
       -o "$cape_dst" 2>/dev/null; then
    SKIN_ARGS+=(--cape="$cape_dst")
  fi

  local server_icons="$dir/server-icons"
  mkdir -p "$server_icons"
  local fetched_icons=0
  for ip in mc.hypixel.net play.mccisland.net play.wynncraft.com 2b2t.org play.cubecraft.net minehut.com; do
    if curl -fsSL --max-time 15 "https://api.mcsrvstat.us/icon/${ip}" \
         -o "$server_icons/${ip}.png" 2>/dev/null; then
      fetched_icons=$((fetched_icons + 1))
    else
      rm -f "$server_icons/${ip}.png"
    fi
  done
  if [ "$fetched_icons" -gt 0 ]; then
    SKIN_ARGS+=(--server-icons-dir="$server_icons")
  fi
}

start_display
fetch_demo_skins

if [ "$MODE" = "screenshots" ] || [ "$MODE" = "all" ]; then
  mkdir -p "$ROOT/data/desktop/screenshots" "$ROOT/website/resources"
  pids=()
  for theme in light dark; do
    (
      echo "Capturing $theme screenshots..."
      out="$WORK/screenshots-$theme"
      "$BIN" --mode=screenshots --theme="$theme" --out="$out" "${SKIN_ARGS[@]}"
      for name in main-menu instance-settings modpack-downloader skin-menu; do
        cp "$out/${name}-${theme}.png" "$ROOT/data/desktop/screenshots/${name}-${theme}.png"
      done
      png_to_webp "$out/hero-${theme}.png" "$ROOT/website/resources/hero-${theme}.webp"
    ) &
    pids+=("$!")
  done
  for pid in "${pids[@]}"; do
    wait "$pid"
  done
  echo "Screenshots updated in data/desktop/screenshots/ and website/resources/hero-{light,dark}.webp"
fi

if [ "$MODE" = "showcase" ] || [ "$MODE" = "all" ]; then
  mkdir -p "$ROOT/website/resources"
  pids=()
  for theme in light dark; do
    (
      echo "Capturing $theme showcase frames (${FPS} fps)..."
      out="$WORK/showcase-$theme"
      "$BIN" --mode=showcase --theme="$theme" --out="$out" --fps="$FPS" "${SKIN_ARGS[@]}"
      png_to_webp "$out/poster.png" "$ROOT/website/resources/showcase-${theme}.webp"
      echo "Encoding website/resources/showcase-${theme}.mp4..."
      encode_mp4 "$out" "$ROOT/website/resources/showcase-${theme}.mp4"
    ) &
    pids+=("$!")
  done
  for pid in "${pids[@]}"; do
    wait "$pid"
  done
  echo "Showcase videos updated in website/resources/showcase-{light,dark}.{mp4,webp}"
fi
