#!/bin/sh
# Builds the named builds, by default those below, in parallel, each in ../mite_build_<name>/. A
# name is a firmware name (src/platform/pico/build_name.cmake) or, for the PC, debug, release or
# checked. Prints the output of those that failed or warned, in order, or with --verbose of all of
# them. For the PC programs, it also creates ../mite_run, where they run, and keeps its copy of
# assets/nes20.db up to date (see docs/llm/pc.md). Builds in the same folder wait for each other, as
# the test scripts each bring the release build up to date first.
#
# Usage: scripts/build.sh [-v | --verbose] [name...]
case "$1" in -h | --help) sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; exit 0 ;; esac
cd "$(dirname "$0")/.."
. tools/configure_build.sh
verbose=
if [ "$1" = -v ] || [ "$1" = --verbose ]; then
    verbose=1
    shift
fi

# Between them, they build every video and audio output (HDMI from the PIO and from the HSTX), the
# TLV320 codec, the USB gamepads on both USB ports and on both chips, the Bluetooth gamepads on both
# chips, a pico-bootLoader build, and all three cores. RISC-V checks that the mapper code fits its
# slot, and its HSTX build that the core 1 code fits scratch X, where each is largest.
builds="${*:-debug release checked
    waveshare_rp2040_pizero_hdmi_piousb waveshare_rp2350_pizero_hdmi
    waveshare_rp2350_pizero_riscv_hdmi waveshare_rp2350_pizero_riscv_composite pico_composite
    pico_w_hdmi pico2_w_hdmi pico2_lcd pico2_riscv_hdmi picoplus_adafruit_fruit_jam_hdmi_piousb}"

logs=$(mktemp -d)
trap 'rm -rf "$logs"' EXIT
trap 'kill 0' INT TERM

for p in $builds; do
    (dir="../mite_build_$p" && mkdir -p "$dir" && exec 9<"$dir" && flock 9 &&
        configure_build "$p" "$dir" && cmake --build "$dir") >"$logs/$p.log" 2>&1 </dev/null &
    echo "$!" >"$logs/$p.pid"
done

failed=""
for p in $builds; do
    status=0
    wait "$(cat "$logs/$p.pid")" || status=1
    [ $status -eq 0 ] || failed="$failed $p"
    if [ $status -eq 0 ] && [ -x "../mite_build_$p/mite_headless" ]; then
        mkdir -p ../mite_run
        cmp -s assets/nes20.db ../mite_run/nes20.db || cp assets/nes20.db ../mite_run/nes20.db
    fi
    # The Pico SDK's RISC-V startup code reserves an empty heap (PICO_HEAP_SIZE=0) with a warning
    if [ $status -ne 0 ] || [ -n "$verbose" ] ||
        grep -v 'crt0_riscv\.S:.*repeat count is zero' "$logs/$p.log" | grep -qiE "warning:|cmake warning"; then
        echo "=== $p ==="
        cat "$logs/$p.log"
    fi
done

if [ -n "$failed" ]; then
    echo "FAILED:$failed"
    exit 1
fi
[ $# -ne 0 ] || echo "All builds built."
