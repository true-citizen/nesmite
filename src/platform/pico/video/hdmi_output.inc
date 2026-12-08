#pragma once

#include <base/mem.hpp>
#include <platform/mcu/audio/audio_output.hpp>
#include <platform/mcu/video/output_common.hpp>
#include <platform/pico/board.hpp>
#include <ui/overlay.hpp>
#include <hardware/gpio.h>
#include <hardware/sync.h>
#include <pico/multicore.h>
#include <atomic>
#include <cstring>
#include <initializer_list>

namespace mite {

// Core 1's side of HDMI, shared by the HSTX and PIO drivers: the data island packets and their audio,
// choosing each output line, and encoding the NES scanlines.
//
// Include it after output_line.inc. Before the include, the driver defines IslandSymbols (an island as
// the DMA reads it), mode() (the HdmiMode sent), encode_header(packet, vsync, island),
// encode_subpacket_byte(packet, byte, island, copy) (which also writes the byte at byte + copy),
// encode_scanline(y, f, cells) (into the line buffer of y's parity), scale_line(colors, scaling, line)
// and clear_lines() (black around the picture). After it, it defines start_signal() and, with 720p,
// stop_signal().

MITE_COLD static void start_signal();
#if MITE_FEATURE_HDMI_720P
MITE_COLD static void stop_signal();
#endif

#if MITE_FEATURE_HDMI_720P
// Set by output_set_resolution(), cleared by core 1 once it has restarted its output
static std::atomic<bool> output_restarting;
#endif

MITE_COLD static void encode_island(Packet& packet, u32 vsync, IslandSymbols& island)
{
    // HDMI 1.4b 5.3.1: as the last byte of the header and of each subpacket
    auto add_parity = [](auto& bytes) {
        bytes[std::size(bytes) - 1] = (u8)bch_parity(bytes, std::size(bytes) - 1);
    };
    add_parity(packet.header);
    for (auto& subpacket : packet.subpackets) {
        add_parity(subpacket);
    }
    encode_header(packet, vsync, island);
    for (u32 byte = 0; byte < 8; byte++) {
        encode_subpacket_byte(packet, byte, island);
    }
}

// The next line's samples, from the queue, into the island of their packet. After it has run dry,
// until it's back at the target, the last sample is repeated (still in the slot before the next).
static void MITE_NEVER_INLINE __attribute__((section(".audio_slot.hdmi"))) encode_audio(IslandSymbols& island)
{
    auto& o = output;
    auto& q = audio_queue;
    o.audio_due -= SAMPLES_PER_PACKET * mode().v_total;
    u32 read = q.read.load(std::memory_order_relaxed);
    u32 available = q.written.load(std::memory_order_acquire) - read;
    bool playing = (o.audio_playing || (s32)available >= audio_target()) && available >= SAMPLES_PER_PACKET;
    audio_output.underruns += o.audio_playing && !playing ? 1 : 0;
    o.audio_playing = playing;
    // the next samples, or the last one repeated (indexed alike, as one loop serves both)
    u32 first = o.audio_playing ? read : read - 1;
    u32 mask = o.audio_playing ? SAMPLES_PER_PACKET - 1 : 0;
    read += o.audio_playing ? SAMPLES_PER_PACKET : 0;

    Packet packet;
    u32 frame = o.audio_frame;
    s32 gain = audio_output.gain;
#pragma GCC unroll 0
    for (u32 i = 0; i < SAMPLES_PER_PACKET; i++) {
        u32 sample = (u16)((q.samples[(first + (i & mask)) % AUDIO_QUEUE_SIZE] * gain) >> 16);
        // the channel status: copying allowed (bit 2), 48 kHz (bit 25)
        u32 status = (frame == 2 || frame == 25) ? 1 : 0;
        frame = (frame + 1 == IEC_BLOCK_FRAMES) ? 0 : frame + 1;
        u32 parity = sample ^ (sample >> 8);
        parity ^= parity >> 4;
        parity = ((0x6996 >> (parity & 0xF)) ^ status) & 1;
        u32 flags = (status << 2) | (parity << 3);
        u32 bch = AUDIO_PARITY.lo[sample & 0xFF] ^ AUDIO_PARITY.hi[sample >> 8] ^ (status ? AUDIO_STATUS_PARITY : 0);
        // per channel, the sample in bits 8-23, then the validity, user data, channel status and
        // parity bits, and the subpacket's BCH parity
        u32 words[2] = {sample << 8, sample | ((flags | (flags << 4)) << 16) | (bch << 24)};
        memcpy(packet.subpackets[i], words, 8);
    }
    o.audio_frame = frame;
    q.read.store(read, std::memory_order_release);

    // The header and bytes 0 and 3 (below the samples) are as encoded at startup. The right channel's
    // bytes 4 and 5 are the left's 1 and 2 (stereo samples would be encoded instead). Unrolled, with
    // the words at fixed offsets: in a loop, the M0+ ran out of registers.
    for (u32 byte = 1; byte <= 2; byte++) {
        encode_subpacket_byte(packet, byte, island, 3);
    }
    for (u32 byte = 6; byte <= 7; byte++) {
        encode_subpacket_byte(packet, byte, island);
    }
}

static constexpr MITE_HOT_RODATA_ALONE Island INFOFRAME_ISLANDS[] = {ISLAND_AVI, ISLAND_ALLM, ISLAND_AUDIO_INFO};

// What the DMA IRQ does at the start of each line's active part, once the DMA is in it: has
// point(kind, island) point the DMA to the next line, which carries the infoframes in the vertical
// blank and, while HDMI plays the audio, the clock about every millisecond and the audio samples once
// a packet's worth is due (waiting out the vertical sync, as their headers are encoded outside it).
MITE_ALWAYS_INLINE static void start_next_line(auto point)
{
    auto& o = output;
    const HdmiMode& m = mode();
    u32 row = o.next_row;
    HdmiLineKind kind = LINE_BLANK;
    if (row < m.v_active) {
        u32 y = row / m.rows_per_line;
        u32 parity = y & 1;
        u32 line_row = row - m.rows_per_line * y;
        // The scanline in the last row, and at 720p black in the first too, so that the bright row sits in
        // the middle: a single dark row of three looked too thin.
        ScanlineMode scanlines = line_row == m.rows_per_line - 1                    ? o.scanlines
            : m.rows_per_line == 3 && line_row == 0 && o.scanlines != SCANLINES_OFF ? SCANLINES_BLACK
                                                                                    : SCANLINES_OFF;
        kind = scanlines == SCANLINES_OFF ? (HdmiLineKind)parity : scanlines == SCANLINES_BLACK ? LINE_BLACK
                                                                                                : (HdmiLineKind)(LINE_DIMMED + parity);
    } else if (m.v_active + m.v_front_porch <= row && row < m.v_active + m.v_front_porch + m.v_sync) {
        kind = LINE_VSYNC;
    }
    o.audio_due += SAMPLES_PER_FRAME;
    Island island = ISLAND_NULL;
    if (row - m.v_active < std::size(INFOFRAME_ISLANDS)) {
        island = INFOFRAME_ISLANDS[row - m.v_active];
    } else if (kind == LINE_VSYNC) {
        island = ISLAND_NULL_VSYNC;
    } else if (row % m.clock_packet_rows == m.clock_packet_rows / 2) {
        island = ISLAND_CLOCK;
    } else if (o.audio_due >= SAMPLES_PER_PACKET * m.v_total) {
        island = o.audio_frame == 0 ? ISLAND_AUDIO_FIRST : ISLAND_AUDIO;
    }
    // no audio packets unless HDMI plays the sound
    bool audio = hdmi_audio_playing();
    island = !audio && island < ISLAND_NULL ? ISLAND_NULL : island;
    o.audio_due = audio ? o.audio_due : 0;
    point(kind, island);
    o.next_row = (row + 1 == m.v_total) ? 0 : row + 1;
    u32 line_count = o.line_count + 1;
    o.line_count = line_count;
    if (row == 1) { // line_count's row, two before next_row
        o.frame_line_count = line_count;
    }
    __sev(); // for core 0 waiting on line_count

    if (island <= ISLAND_AUDIO_FIRST) {
        encode_audio(o.islands[island]);
    } else if (!audio) {
        audio_output_feed();
    }
}

// Encodes each NES scanline into the line buffer not being sent, while the output lines before it
// are. Returns only for a restart, at the start of a frame.
MITE_HOT static void MITE_NEVER_INLINE __scratch_x("hdmi") scanline_loop()
{
    auto& o = output;
    const HdmiMode& m = mode();
    u32 rows_per_line = m.rows_per_line;
    // zeroed inline: on the M0+, initializers would call memset, in core 0's banks
    FrameOverlay f;
    LineCells cells;
    mem_fill_aligned4(f, 0);
    mem_fill_aligned4(cells, 0);
    f.scaling = SCALING_MODES;
    auto wait_for = [&](u32 line) {
        while ((s32)(o.line_count - line) < 0) {
            __wfe(); // for the DMA IRQ
        }
    };
    // line_count at the frame's row 0 (the signal starts in the vertical blank before it), and the
    // frame's number, which carries on across restarts
    u32 frame_start = m.v_total;
    for (u32 frame = screen.next.load(std::memory_order_relaxed) >> 8;; frame++, frame_start += m.v_total) {
#if MITE_FEATURE_HDMI_720P
        if (output_restarting.load(std::memory_order_acquire)) {
            return;
        }
#endif
        // The overlay, the palette and the picture's settings are taken a little before the first
        // line's window, for its colors (all of them when the dimming changes).
        wait_for(frame_start - rows_per_line - FRAME_SETUP_LINES);
        f.shown = std::atomic_ref(overlay.shown).load(std::memory_order_acquire);
        f.palette = screen.palette_version.load(std::memory_order_acquire);
        f.crop = screen.crop.load(std::memory_order_relaxed);
        ScanlineMode scanlines = screen.scanlines.load(std::memory_order_relaxed);
        // without dimmed rows (the RP2040), any as black
        if (!MITE_FEATURE_DIMMED_SCANLINES && scanlines != SCANLINES_OFF) {
            scanlines = SCANLINES_BLACK;
        }
        o.scanlines = scanlines;
        f.row = ~0u;
        if (ScalingMode scaling = screen.scaling.load(std::memory_order_relaxed); f.scaling != scaling) {
            // the buffers aren't shown in the vertical blank
            f.scaling = scaling;
            clear_lines();
        }
        for (u32 y = 0; y < NES_HEIGHT; y++) {
            // ahead of the line's window, for its colors as written so far (checked again in it)
            set_line(y, f, cells);
            u32 line = frame_start + rows_per_line * y - rows_per_line;
            wait_for(line);
            // late (never expected): the line shows what its buffer holds
            u32 id = (frame << 8) | y;
            if ((s32)(o.line_count - line) < (s32)rows_per_line) {
                set_line(y, f, cells);
                encode_scanline(y, f, cells);
            }
            o.late_lines += (s32)(o.line_count - line) >= (s32)rows_per_line ? 1 : 0;
            screen.next.store((y + 1 < NES_HEIGHT) ? id + 1 : (frame + 1) << 8, std::memory_order_release);
            __sev();
#if MITE_FEATURE_DIMMED_SCANLINES
            // its dimmed copy, from its unpacked pixels, by the line's last row
            if (scanlines == SCANLINES_DIMMED) {
                if ((s32)(o.line_count - line) < (s32)(2 * rows_per_line - 1)) {
                    scale_line(o.dimmed_colors, f.scaling, o.lines[2 + (y & 1)]);
                }
                o.late_lines += (s32)(o.line_count - line) >= (s32)(2 * rows_per_line - 1) ? 1 : 0;
            }
#endif
        }
    }
}

// The line colors' first state and the packets, before the driver's hardware
MITE_COLD static void prepare_signal()
{
    auto& o = output;
    const HdmiMode& m = mode();
    o.colors_key.colors.emphasis = 0xFF;
    o.colors_key.shade = 0xFF;
    set_line_color(SLOT_SHADOW, SHADOW_COLOR);
    set_line_color(SLOT_BLACK, 0);
    o.unpacked_pixels[NES_WIDTH / 4] = BLACK_PIXELS;

    // CTA-861 6.4: payload byte n is at subpackets[n / 7][n % 7], the checksum first
    auto info_frame = [](u8 type, u8 version, std::initializer_list<u8> payload) {
        Packet packet = {{type, version, (u8)payload.size()}};
        u32 sum = type + version + payload.size();
        u32 n = 1;
        for (u8 byte : payload) {
            packet.subpackets[n / 7][n % 7] = byte;
            sum += byte;
            n++;
        }
        packet.subpackets[0][0] = (u8)-sum;
        return packet;
    };
    // RGB with the active format given, underscanned; the picture's aspect; full range IT content,
    // which is a game (so that displays may cut their processing delay); the VIC
    Packet avi = info_frame(0x82, 2, {0x12, m.picture_aspect, 0x88, m.vic, 0x30, 0, 0, 0, 0, 0, 0, 0, 0});
    encode_island(avi, m.sync_idle(), o.islands[ISLAND_AVI]);
    // ALLM: asks the display for its low latency mode
    Packet allm = info_frame(0x81, 1, {0xD8, 0x5D, 0xC4, 1, 0x02, 0, 0});
    encode_island(allm, m.sync_idle(), o.islands[ISLAND_ALLM]);
    // 2 channels, the rest as in the stream (HDMI 1.4b 8.2.2)
    Packet audio_info = info_frame(0x84, 1, {0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    encode_island(audio_info, m.sync_idle(), o.islands[ISLAND_AUDIO_INFO]);
    Packet clock = {{0x01}};
    for (auto& subpacket : clock.subpackets) {
        const u8 values[7] = {0, (u8)(m.audio_cts >> 16), (u8)(m.audio_cts >> 8), (u8)m.audio_cts, AUDIO_N >> 16, (u8)(AUDIO_N >> 8), (u8)AUDIO_N};
        memcpy(subpacket, values, 7);
    }
    encode_island(clock, m.sync_idle(), o.islands[ISLAND_CLOCK]);
    // silence, for the bytes encode_audio() leaves, and the header with its B flags
    for (u32 first : {0, 1}) {
        Packet audio = {{0x02, (1u << SAMPLES_PER_PACKET) - 1, (u8)(first << 4)}};
        encode_island(audio, m.sync_idle(), o.islands[first ? ISLAND_AUDIO_FIRST : ISLAND_AUDIO]);
    }
    for (u32 vsync : {m.sync_idle(), m.sync_active}) {
        Packet null = {};
        encode_island(null, vsync, o.islands[vsync == m.sync_active ? ISLAND_NULL_VSYNC : ISLAND_NULL]);
    }
}

// The setup and the loop are separate calls, so that their stack frames don't add up on core 1's
// small stack.
static void core1_main()
{
    for (;;) {
        start_signal();
#if MITE_FEATURE_HDMI_720P
        // From here the line IRQ feeds the audio output, which core 0 kept fed during the restart
        output_restarting.store(false, std::memory_order_release);
#endif
        scanline_loop();
#if MITE_FEATURE_HDMI_720P
        stop_signal();
        // zeroed as at startup, the output reading the queue from 0
        memset(&output, 0, sizeof(output));
        audio_queue.written.store(0, std::memory_order_relaxed);
        audio_queue.read.store(0, std::memory_order_relaxed);
#endif
    }
}

MITE_COLD void output_start()
{
    output_init_screen();
    // DDC: unused, but some displays need pull-ups, which not every board has. Set here rather than at
    // each restart, because on some boards (the Fruit Jam) these pins are also the audio codec's I2C.
#ifdef MITE_HDMI_DDC_GPIOS
    for (u32 gpio : HDMI_DDC_GPIOS) {
        gpio_init(gpio);
        gpio_pull_up(gpio);
    }
#endif
    multicore_launch_core1(core1_main);
}

#if MITE_FEATURE_HDMI_720P
// Core 1 restarts its output (core1_main()), while core 0 waits as it touches the audio queue. The
// audio output plays on, then follows the new rate. Resetting core 1 instead (multicore_reset_core1())
// made the RISC-V cores miss line IRQs.
MITE_COLD void output_set_resolution(Resolution resolution)
{
    output_resolution = resolution;
    output_restarting.store(true, std::memory_order_release);
    while (output_restarting.load(std::memory_order_acquire)) {
        audio_output_hold();
    }
    audio_output_timing_changed();
}
#endif

u32 output_line_count()
{
    return output.line_count;
}

u32 output_frame_line_count()
{
    return output.frame_line_count;
}

u32 output_late_lines()
{
    return output.late_lines;
}

} // namespace mite
