#!/bin/sh
# Builds the UF2 files of a release into ../mite_release/<version>/, the version being the project's in
# CMakeLists.txt, each named nesmite_<build's name>.uf2. Each builds afresh in its own folder there, so
# that no option left in a development build's cache gets in. The tree must be committed, so that the
# files match a commit.
#
# Usage: scripts/release.sh
case "$1" in -h | --help) sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; exit 0 ;; esac
set -e
cd "$(dirname "$0")/.."
. tools/configure_build.sh

# As the setup pages in docs/setup/ give them for the boards they cover
builds="waveshare_rp2040_pizero_hdmi waveshare_rp2350_pizero_hdmi
    pico_hdmi pico_composite pico_w_hdmi pico_w_composite pico2_hdmi pico2_composite pico2_w_hdmi
    pico2_w_composite
    picones_mini_rp2040_hdmi picones_mini_rp2350_hdmi picones_micro_hdmi_piousb
    adafruit_feather_rp2040_hdmi adafruit_feather_rp2040_dvi_hdmi adafruit_feather_rp2350_hdmi
    adafruit_metro_rp2040_hdmi adafruit_metro_rp2350_hdmi adafruit_fruit_jam_hdmi_piousb"

if [ -n "$(git status --porcelain)" ]; then
    echo "Commit or stash the changes first." >&2
    exit 1
fi
version=$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' CMakeLists.txt | head -n 1)
out="../mite_release/$version"
rm -rf "$out"
mkdir -p "$out/build"

logs=$(mktemp -d)
trap 'rm -rf "$logs"' EXIT
trap 'kill 0' INT TERM

for name in $builds; do
    (configure_build "$name" "$out/build/$name" --fresh &&
        cmake --build "$out/build/$name" --target mite_uf2) >"$logs/$name.log" 2>&1 </dev/null &
    echo "$!" >"$logs/$name.pid"
done

failed=""
for pid in "$logs"/*.pid; do
    name=$(basename "$pid" .pid)
    if ! wait "$(cat "$pid")"; then
        failed="$failed $name"
        echo "=== $name ==="
        cat "$logs/$name.log"
    fi
done
if [ -n "$failed" ]; then
    echo "FAILED:$failed"
    exit 1
fi

for name in $builds; do
    cp "$out/build/$name/mite.uf2" "$out/nesmite_$name.uf2"
done
rm -rf "$out/build"
echo "NESmite $version, commit $(git rev-parse --short HEAD):"
ls "$out"
