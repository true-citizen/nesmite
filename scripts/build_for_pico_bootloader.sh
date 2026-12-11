#!/bin/sh
# Builds the firmware for pico-bootLoader (docs/llm/boards.md), for the HW_CONFIGs given or by default
# all that NESmite supports, each in ../mite_pico_bootloader/build/<name>/ with MITE_PICO_BOOTLOADER on. Copies
# their UF2 files to ../mite_pico_bootloader/emu/<HW_CONFIG>/picoNESmite.uf2, as on the SD card.
#
# Usage: scripts/build_for_pico_bootloader.sh [HW_CONFIG...]
case "$1" in -h | --help) sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; exit 0 ;; esac
cd "$(dirname "$0")/.."
. tools/configure_build.sh

# Each HW_CONFIG's build, with the USB gamepads on the port pico-bootLoader uses
build_of() {
    case "$1" in
    2) echo picoplus_pico2_hdmi ;;
    5) echo picoplus_adafruit_metro_rp2350_hdmi ;;
    6) echo picoplus_picones_mini_rp2350_hdmi ;;
    7) echo picoplus_waveshare_rp2350_pizero_hdmi_piousb ;;
    8) echo picoplus_adafruit_fruit_jam_hdmi_piousb ;;
    9) echo picoplus_picones_micro_hdmi_piousb ;;
    13) echo picoplus_murmulator_m2_hdmi ;;
    14) echo picoplus_adafruit_feather_rp2350_hdmi_piousb ;;
    15) echo picoplus_olimex_pico_pc_hdmi ;;
    17) echo picoplus_pico_computer_3_hdmi ;;
    18) echo picoplus_waveshare_rp2350_pizero_liu_pcb_hdmi_piousb ;;
    *) return 1 ;;
    esac
}
configs="${*:-2 5 6 7 8 9 13 14 15 17 18}"
out=../mite_pico_bootloader
for hw in $configs; do
    build_of "$hw" >/dev/null || { echo "NESmite has no build for pico-bootLoader's HW_CONFIG $hw"; exit 1; }
done

logs=$(mktemp -d)
trap 'rm -rf "$logs"' EXIT
trap 'kill 0' INT TERM

for hw in $configs; do
    name=$(build_of "$hw")
    (configure_build "$name" "$out/build/$name" -DMITE_PICO_BOOTLOADER=ON &&
        cmake --build "$out/build/$name" --target mite_uf2 &&
        mkdir -p "$out/emu/$hw" && cp "$out/build/$name/mite.uf2" "$out/emu/$hw/picoNESmite.uf2") >"$logs/$hw.log" 2>&1 </dev/null &
    echo "$!" >"$logs/$hw.pid"
done

failed=""
for hw in $configs; do
    if ! wait "$(cat "$logs/$hw.pid")"; then
        failed="$failed $hw"
        echo "=== HW_CONFIG $hw: $(build_of "$hw") ==="
        cat "$logs/$hw.log"
    fi
done
if [ -n "$failed" ]; then
    echo "FAILED:$failed"
    exit 1
fi
ls "$out"/emu/*/picoNESmite.uf2
