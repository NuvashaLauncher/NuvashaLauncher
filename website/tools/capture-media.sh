#!/usr/bin/env bash
# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Generate identical light & dark screenshots and showcase videos from the
# live Nuvasha Launcher GTK 4 UI using build/website/nuvasha-capture-media.

set -euo pipefail

MODE="${1:-all}"
FPS="${CAPTURE_FPS:-60}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${CAPTURE_MEDIA_BIN:-$ROOT/build/website/nuvasha-capture-media}"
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
  echo "error: $BIN not found; run 'meson compile -C build nuvasha-capture-media' first." >&2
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
    # Use the same software renderer as the recorder for headless surfaces.
    export GSK_RENDERER="${GSK_RENDERER:-cairo}"
    export GDK_BACKEND=broadway
    export BROADWAY_DISPLAY=":$disp_num"
    unset WAYLAND_DISPLAY DISPLAY
  fi
}

png_to_webp() {
  local src="$1" dst="$2"
  if command -v cwebp >/dev/null 2>&1; then
    cwebp -quiet -lossless "$src" -o "$dst"
  elif command -v magick >/dev/null 2>&1; then
    magick "$src" -define webp:lossless=true "$dst"
  elif command -v convert >/dev/null 2>&1; then
    convert "$src" -define webp:lossless=true "$dst"
  else
    echo "error: need 'cwebp' or ImageMagick 'magick'/'convert' to produce $dst" >&2
    exit 1
  fi
}

encode_mp4() {
  local dst="$1"
  local codec=(-c:v libopenh264 -b:v 5500k)
  if command -v ffmpeg >/dev/null && ffmpeg -encoders 2>/dev/null | grep -E 'libx264 |libopenh264 ' >/dev/null; then
    if ffmpeg -encoders 2>/dev/null | grep 'libx264 ' >/dev/null; then
      codec=(-c:v libx264 -preset fast -crf 17 -tune animation)
    fi
    ffmpeg -y -loglevel error -f rawvideo -pixel_format bgra -video_size 1152x768 \
      -framerate "$FPS" -i pipe:0 "${codec[@]}" -g "$((FPS * 3))" \
      -pix_fmt yuv420p -movflags +faststart "$dst"
  elif command -v gst-launch-1.0 >/dev/null; then
    gst-launch-1.0 -q fdsrc fd=0 ! rawvideoparse format=bgra width=1152 height=768 framerate="$FPS/1" \
      ! videoconvert ! video/x-raw,format=I420 \
      ! openh264enc bitrate=5500000 complexity=medium gop-size="$((FPS * 3))" \
      ! h264parse ! mp4mux faststart=true ! filesink location="$dst"
  else
    echo "An H.264 encoder for FFmpeg or GStreamer is required." >&2
    exit 1
  fi
}

fetch_catalog_icons() {
  local dir="$1"
  mkdir -p "$dir"
  local agent="NuvashaLauncher${CAPTURE_VERSION:+/$CAPTURE_VERSION}"
  local entries=(
    "fabric-api|https://cdn.modrinth.com/data/P7dR8mSH/icon.png"
    "lithium|https://cdn.modrinth.com/data/gvQqBUqZ/bcc8686c13af0143adf4285d741256af824f70b7_96.webp"
    "iris|https://cdn.modrinth.com/data/YL57xq9U/18d0e7f076d3d6ed5bedd472b853909aac5da202_96.webp"
    "modmenu|https://cdn.modrinth.com/data/mOgUt4GM/5a20ed1450a0e1e79a1fe04e61bb4e5878bf1d20.png"
    "ferrite-core|https://cdn.modrinth.com/data/uXXizFIs/222a126f26f8f9ae1eb339f3b767677f18bff31f_96.webp"
    "appleskin|https://cdn.modrinth.com/data/EsAfCjCV/icon.png"
    "immediatelyfast|https://cdn.modrinth.com/data/5ZwdcRci/e57b6b451425692ac17ad322d5e14bea686a383a_96.webp"
    "fabulously-optimized|https://cdn.modrinth.com/data/1KVo5zza/a39a1c98b424bcd29aaf3141c4f1589b2fdb51f8_96.webp"
    "vanilla-perfected|https://cdn.modrinth.com/data/1ocGzRHv/ebec737126db7637001194ca5560ae58413d338f_96.webp"
    "additive|https://cdn.modrinth.com/data/paoFU4Vl/fdd1d9a393ea0856f12ce2b315e50a389bcc374c_96.webp"
    "adrenaline|https://cdn.modrinth.com/data/BYN9yKrV/98f14519960b17418d5ba5ebfdc46c85154ad87b_96.webp"
    "create_plus|https://cdn.modrinth.com/data/t1tOiUHZ/02e664d639c9ad8fed670148dbcc22a26d59e992_96.webp"
    "remarkably|https://cdn.modrinth.com/data/MNW3LUwK/261aff94d278ed76dca6abf3e50bd589d58a55d6_96.webp"
    "aged|https://cdn.modrinth.com/data/i4XHCd7Q/08f0c63df56b34270bc77d39fa8e448de20b7c05.png"
  )
  command -v curl >/dev/null 2>&1 || return 0
  local -a jobs=()
  for entry in "${entries[@]}"; do
    fetch_catalog_icon "$dir" "$agent" "$entry" &
    jobs+=("$!")
    if (( ${#jobs[@]} == 4 )); then
      wait "${jobs[@]}"
      jobs=()
    fi
  done
  if (( ${#jobs[@]} )); then
    wait "${jobs[@]}"
  fi
}

fetch_catalog_icon() {
  local dir="$1" agent="$2" entry="$3"
  local slug="${entry%%|*}" url="${entry#*|}"
  local raw="$dir/$slug.${url##*.}" dst="$dir/$slug.png"
  if ! curl -fsSL --connect-timeout 4 --max-time 15 -A "$agent" "$url" -o "$raw" 2>/dev/null; then
    rm -f "$raw"
    return
  fi
  if [[ "$raw" != "$dst" ]]; then
    if command -v magick >/dev/null; then
      magick "$raw" "$dst" 2>/dev/null || rm -f "$dst"
    elif command -v ffmpeg >/dev/null; then
      ffmpeg -nostdin -y -loglevel error -i "$raw" "$dst" 2>/dev/null || rm -f "$dst"
    fi
    rm -f "$raw"
  fi
}

[[ "$FPS" =~ ^[1-9][0-9]?$|^1[01][0-9]$|^120$ ]] || { echo "CAPTURE_FPS must be 1 to 120" >&2; exit 1; }
[[ "$MODE" =~ ^(all|screenshots|showcase)$ ]] || { echo "Unknown capture mode $MODE" >&2; exit 1; }
export GSETTINGS_SCHEMA_DIR="$(dirname "$BIN")/../data/schemas"
export NUVASHALAUNCHER_ART_DIR="$ROOT/data"
mkdir -p "$WORK/images" "$WORK/resources"
seed_file="$ROOT/website/resources/capture-icon-seed"
if [[ "$MODE" == all ]]; then
  export CAPTURE_ICON_SEED="${CAPTURE_ICON_SEED:-$RANDOM-$RANDOM}"
  printf '%s\n' "$CAPTURE_ICON_SEED" > "$WORK/resources/capture-icon-seed"
else
  saved_seed=$(<"$seed_file")
  if [[ -z "$saved_seed" || "${CAPTURE_ICON_SEED:-$saved_seed}" != "$saved_seed" ]]; then
    echo "Use the website-media target to change the icon arrangement." >&2
    exit 1
  fi
  export CAPTURE_ICON_SEED="$saved_seed"
fi
export GTK_A11Y=none LC_ALL=C.UTF-8 TZ=UTC
fetch_catalog_icons "$WORK/catalog-icons"
export CAPTURE_CATALOG_ICONS_DIR="$WORK/catalog-icons"
start_display
for theme in light dark; do
  if [[ "$MODE" != showcase ]]; then
    echo "Capturing $theme screenshots..."
    out="$WORK/screenshots-$theme"
    "$BIN" --mode=screenshots --theme="$theme" --out="$out"
    for name in main-menu instance-settings modpack-downloader skin-menu; do
      cp "$out/$name-$theme.png" "$WORK/images/"
    done
    png_to_webp "$out/hero-$theme.png" "$WORK/resources/hero-$theme.webp"
  fi
  if [[ "$MODE" != screenshots ]]; then
    echo "Recording $theme showcase at $FPS fps..."
    out="$WORK/showcase-$theme"
    "$BIN" --mode=showcase --theme="$theme" --out="$out" --fps="$FPS" |
      encode_mp4 "$WORK/resources/showcase-$theme.mp4"
    png_to_webp "$out/poster.png" "$WORK/resources/showcase-$theme.webp"
  fi
done
mkdir -p "$ROOT/data/desktop/screenshots" "$ROOT/website/resources"
cp "$WORK/images/." -r "$ROOT/data/desktop/screenshots/"
cp "$WORK/resources/." -r "$ROOT/website/resources/"
