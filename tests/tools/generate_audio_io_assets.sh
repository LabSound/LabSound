#!/bin/sh
# Regenerate small codec fixtures under tests/assets/ (requires ffmpeg/ffprobe).
set -eu
ROOT=$(git rev-parse --show-toplevel)
OUT="$ROOT/tests/assets"
mkdir -p "$OUT"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
ffmpeg -y -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=0.25" \
  -ac 1 -c:a pcm_s16le "$TMP/ref.wav" >/dev/null 2>&1
ffmpeg -y -i "$TMP/ref.wav" -c:a flac "$OUT/ref_440.flac" >/dev/null 2>&1
ffmpeg -y -i "$TMP/ref.wav" -c:a libmp3lame -b:a 128k "$OUT/ref_440.mp3" >/dev/null 2>&1
ffmpeg -y -i "$TMP/ref.wav" -c:a libopus -b:a 64k "$OUT/ref_440.opus" >/dev/null 2>&1
ffmpeg -y -ss 0 -t 0.15 -i "$ROOT/assets/samples/voice.ogg" -c:a copy \
  "$OUT/voice_excerpt.ogg" >/dev/null 2>&1
echo "wrote codec fixtures to $OUT"
