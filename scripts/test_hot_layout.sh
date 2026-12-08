#!/bin/sh
# Checks that hot code doesn't rely on where the toolchain happens to put other data: relinks the
# firmware with its default data blocks shifted, and fails if a hot function's size changes, as it
# does when it reaches a global or table from a farther base. The reference has the same arrays, 1 byte
# long, as adding them alone can change how GCC breaks ties in unrelated code: so only data placement
# can fail it. Hazard3 isn't shifted, as its bases reach far enough not to care.
# Also checks, on all three cores, that hot code leaves no inlining decision to GCC
# (scripts/check_hot_inlining.py). A firmware that already passed isn't checked again.
#
# Usage: scripts/test_hot_layout.sh
case "$1" in -h | --help) sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; exit 0 ;; esac

cd "$(dirname "$0")/.." || exit 1
BUILDS="waveshare_rp2040_pizero_hdmi_piousb pico2_w_hdmi waveshare_rp2350_pizero_riscv_hdmi"
SHIFTS="20 68"
HOT='cpu_steps|emu_detail::|draw_scanline|plan_background|scanline_load|begin_scanline|finish_scanline|ppu_tick|ppu_mem|catch_up|handle_dma|handle_events|mix_samples|record_|dmc_advance|frame_tick|apu_mem|palette_decoder_fill|palette_decoder_transform|pack_scanline|frontend_get_scanline|scanline_loop|encode_audio|audio_output_feed|i2s_feed|pwm_feed|gamepad_update|bluetooth_update'
ELF=mite_pico.elf

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

sizes() {
    "$nm" -C -S "$1" | awk -v hot="$HOT" '$3 ~ /^[tT]$/ && $0 ~ hot { name = $0; sub(/^[^ ]+ [^ ]+ . /, "", name); print name "\t" $2 }' | sort
}

relink() {
    work="$tmp/$name.$1"
    mkdir "$work"
    {
        echo "__attribute__((no_reorder, used)) unsigned char layout_shift_bss[$1];"
        echo "__attribute__((no_reorder, used)) extern const unsigned char layout_shift_rodata[$1] = {1};"
        echo "__attribute__((no_reorder, used)) unsigned char layout_shift_data[$1] = {1};"
    } >"$work/shift.cpp"
    (cd "$build" && eval "$(echo "$link" | sed "s#-o $ELF#-o $work/shifted.elf#") $work/shift.cpp") || return 1
    sizes "$work/shifted.elf" >"$work/shifted"
}

check_shift() {
    relink "$1" || return 1
    cmp -s "$tmp/$name.reference" "$work/shifted" && return 0
    touch "$tmp/placement_failed"
    echo "$name, shifted by $1:"
    diff "$tmp/$name.reference" "$work/shifted" | grep '^>' | cut -f1 | cut -c3- | sed 's/^/  /'
    return 1
}

check_build() {
    scripts/check_hot_inlining.py "$build/$ELF" "$HOT" >"$tmp/$name.inlining.log" &
    pids="$!"
    case $name in *riscv*) shifts= ;; *) shifts=$SHIFTS ;; esac
    status=0
    if [ -n "$shifts" ]; then
        if relink 1 >"$tmp/$name.1.log" 2>&1; then
            mv "$work/shifted" "$tmp/$name.reference"
        else
            status=1 shifts=
        fi
    fi
    for shift in $shifts; do
        check_shift "$shift" >"$tmp/$name.$shift.log" 2>&1 &
        pids="$pids $!"
    done
    for pid in $pids; do
        wait "$pid" || status=1
    done
    [ "$status" = 0 ] && echo "$hash" >"$stamp"
    return "$status"
}

pids=
for name in $BUILDS; do
    scripts/build.sh "$name" || exit 1
    build="../mite_build_$name"
    stamp="$build/hot_layout_passed"
    hash=$(cat scripts/test_hot_layout.sh scripts/check_hot_inlining.py "$build/$ELF" | sha256sum)
    [ "$(cat "$stamp" 2>/dev/null)" = "$hash" ] && continue
    rm -f "$stamp"
    link=$(ninja -C "$build" -t commands "$ELF" | tail -n 1 | sed 's/^: && //; s/ && .*$//')
    nm=$(echo "$link" | sed 's/ .*//; s/g++$/nm/')
    check_build &
    pids="$pids $!"
done

failed=0
for pid in $pids; do
    wait "$pid" || failed=1
done
cat "$tmp"/*.log 2>/dev/null

if [ -e "$tmp/placement_failed" ]; then
    echo "These functions depend on where unpinned data lands. Tag what they use: see MITE_HOT_BSS."
fi
[ "$failed" = 0 ] || exit 1
echo "Hot code doesn't depend on data placement or on GCC's inlining choices."
