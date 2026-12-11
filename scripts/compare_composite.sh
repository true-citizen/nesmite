#!/bin/sh
# Compares the composite output with a modeled NES as pictures, through a modeled TV: checks that the
# comparison holds, then game frames. Needs mite_headless from a release build, the test plan's scenes
# (tools/composite/scenes.sh) and ImageMagick. See tools/composite/compare_composite.cpp and
# docs/llm/composite_output.md.
#
# Writes to ../mite_build_composite/, a PNG per scene and TV: ours, the NES, and where they differ.
#
# Usage: scripts/compare_composite.sh [--grille]
#
# --grille lays phosphor stripes over the pictures, to look at at full size, and leaves the scores.
case "$1" in -h | --help) sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; exit 0 ;; esac
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"
out="$root/../mite_build_composite"
headless="$root/../mite_build_release/mite_headless"
scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

. "$root/tools/composite/fake_sdk.sh"
fake_sdk "$scratch"

g++ -std=c++20 -O2 -DMITE_FEATURE_COMPOSITE_VIDEO=1 -DMITE_FEATURE_AUDIO_HDMI=0 -DMITE_FEATURE_AUDIO_I2S=1 -DMITE_FEATURE_AUDIO_PWM=1 -DMITE_MCU -DMITE_PICO $(pico_board_flags) \
    -I"$scratch" -I"$root/src" -I"$root/src/platform/pico/video" \
    "$root/tools/composite/compare_composite.cpp" "$root/src/emu/palette.cpp" "$root/src/ui/overlay.cpp" -o "$scratch/compare_composite"
"$scratch/compare_composite"

mkdir -p "$out"
. "$root/tools/composite/scenes.sh"
capture_scenes "$headless" "$scratch"

"$scratch/compare_composite" $1 "$out" "$scratch"/*.colors

cd "$out"
for ours in *_ours.ppm; do
    base="${ours%_ours.ppm}"
    magick "${base}_difference.ppm" -filter point -resize 400% "${base}_difference.png"
    montage "$ours" "${base}_nes.ppm" "${base}_difference.png" -tile 3x1 -geometry +4+4 "$base.png"
    rm -f "$ours" "${base}_nes.ppm" "${base}_difference.ppm" "${base}_difference.png"
done
for pattern in h40_*.ppm; do
    magick "$pattern" "${pattern%.ppm}.png"
    rm -f "$pattern"
done
echo "Pictures in $(cd "$out" && pwd)"
