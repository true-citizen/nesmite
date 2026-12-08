#pragma once

#include <platform/mcu/video/output_common.hpp>
#include <bit>

namespace mite {

// The HDMI signal both drivers send (hdmi_pio.cpp, and hdmi_hstx.cpp from the RP2350's HSTX): the
// video modes, the symbols and the packets. Included first.

// HDMI 1.4b 5.2: the active part follows a preamble and a guard band. A data island, in each line's
// blanking, is a preamble, a guard band, a packet and a guard band, at one hsync level, and a control
// period of 12 or more pixels separates it from the video's preamble.
static constexpr u32 PREAMBLE = 8;
static constexpr u32 GUARD_BAND = 2;
static constexpr u32 PACKET_WIDTH = 32;
static constexpr u32 ISLAND_WIDTH = GUARD_BAND + PACKET_WIDTH + GUARD_BAND;

// 48 kHz audio, the same mono samples on both channels, in full packets. The display rebuilds the audio
// clock as the pixel clock * N / (128 * CTS): with SAMPLES_PER_FRAME per output frame, CTS is that of
// the standard pixel clock (HDMI 1.4b 7.2.1), whatever the actual one.
static constexpr u32 SAMPLES_PER_PACKET = 4;
static constexpr u32 AUDIO_N = 6144;
static constexpr u32 IEC_BLOCK_FRAMES = 192; // of the channel status (IEC 60958-3)
static_assert(IEC_BLOCK_FRAMES % SAMPLES_PER_PACKET == 0); // a block starts with a packet

// A video mode (CEA-861): a line's blanking pixels (front porch, sync, back porch) and active ones, a
// frame's active lines, front porch, sync and lines in all, the active sync level, the pixel each
// line's island starts at, and the pixel clock. The rest follows from those (hdmi_mode()).
struct HdmiMode final
{
    u32 h_front_porch;
    u32 h_sync;
    u32 h_back_porch;
    u32 h_active;
    u32 v_active;
    u32 v_front_porch;
    u32 v_sync;
    u32 v_total;
    u32 sync_active;
    u32 island_start;
    u32 pixel_khz;
    u8 vic;
    u8 picture_aspect; // as coded
    u32 rows_per_line; // of each NES line, each of its pixels as many output pixels wide
    u32 audio_cts;
    u32 clock_packet_rows; // between audio clock packets: about a millisecond, the time of N / 128 samples

    constexpr u32 h_blank() const
    {
        return h_front_porch + h_sync + h_back_porch;
    }

    constexpr u32 h_total() const
    {
        return h_blank() + h_active;
    }

    constexpr u32 sync_idle() const
    {
        return sync_active ^ 1;
    }

    // The hsync level at pixel x of a line's blanking
    constexpr u32 hsync_at(u32 x) const
    {
        return (h_front_porch <= x && x < h_front_porch + h_sync) ? sync_active : sync_idle();
    }

    constexpr u32 island_end() const
    {
        return island_start + PREAMBLE + ISLAND_WIDTH;
    }

    constexpr u32 island_hsync() const
    {
        return hsync_at(island_start);
    }

    // the video preamble's start
    constexpr u32 video_lead() const
    {
        return h_blank() - PREAMBLE - GUARD_BAND;
    }
};

static constexpr HdmiMode hdmi_mode(HdmiMode m)
{
    m.rows_per_line = m.v_active / NES_HEIGHT;
    m.audio_cts = (u32)((u64)AUDIO_N * m.h_total() * m.v_total / (128 * SAMPLES_PER_FRAME));
    m.clock_packet_rows = (m.pixel_khz + m.h_total() / 2) / m.h_total();
    return m;
}

// By resolution
static constexpr HdmiMode HDMI_MODES[RESOLUTIONS] = {
    // 640x480 at 60 Hz (VIC 1), negative syncs, each island at the start of the sync pulse. Pixels
    // 0.1% above the standard 25.175 MHz, as the PLLs can't make it.
    hdmi_mode({.h_front_porch = 16, .h_sync = 96, .h_back_porch = 48, .h_active = 640, .v_active = 480, .v_front_porch = 10, .v_sync = 2, .v_total = 525, .sync_active = 0, .island_start = 16, .pixel_khz = 25200, .vic = 1, .picture_aspect = 0x18}),
    // 1280x720 at 60 Hz (VIC 4), positive syncs, each island after the sync pulse (too short for it).
    // Pixels 0.2% above the standard 74.25 MHz.
    hdmi_mode({.h_front_porch = 110, .h_sync = 40, .h_back_porch = 220, .h_active = 1280, .v_active = 720, .v_front_porch = 5, .v_sync = 5, .v_total = 750, .sync_active = 1, .island_start = 150, .pixel_khz = 74400, .vic = 4, .picture_aspect = 0x28}),
};
static_assert([] {
    for (u32 r = 0; r < RESOLUTIONS; r++) {
        const HdmiMode& m = HDMI_MODES[r];
        bool timed = m.v_active == m.rows_per_line * NES_HEIGHT && (r >= std::size(HDMI_TIMINGS) || HDMI_TIMINGS[r] == hdmi_timing(m.pixel_khz, m.h_total(), m.v_total, m.rows_per_line));
        bool island = m.hsync_at(m.island_end() - 1) == m.island_hsync() && (m.island_hsync() == m.sync_idle() || m.island_start >= m.h_front_porch);
        bool video = m.island_end() + 12 <= m.video_lead() + PREAMBLE && m.hsync_at(m.video_lead()) == m.sync_idle();
        bool audio = (u64)m.audio_cts * 128 * SAMPLES_PER_FRAME == (u64)AUDIO_N * m.h_total() * m.v_total;
        if (!timed || !island || !video || !audio) {
            return false;
        }
    }
    return true;
}());

// TMDS data lanes: blue (with the syncs), green and red
static constexpr u32 LANES = 3;
// by (vsync << 1) | hsync, as levels on lane 0, or by CTL bits on lanes 1 and 2
static constexpr u32 CONTROL_SYMBOLS[4] = {0x354, 0x0AB, 0x154, 0x2AB};
static constexpr u32 TERC4_SYMBOLS[16] = {0x29C, 0x263, 0x2E4, 0x2E2, 0x171, 0x11E, 0x18E, 0x13C, 0x2CC, 0x139, 0x19C, 0x2C6, 0x28E, 0x271, 0x163, 0x2C3};
// by lane, the guard band before the active part
static constexpr u32 VIDEO_GUARD_SYMBOLS[LANES] = {0x2CC, 0x133, 0x2CC};
static constexpr u32 ISLAND_GUARD_SYMBOL = 0x133; // on lanes 1 and 2

// HDMI 1.4b 5.3.2: the BCH parity of bytes, with the bits sent in order
static constexpr u32 bch_parity(const u8* bytes, u32 count)
{
    u32 parity = 0;
    for (u32 i = 0; i < count; i++) {
        parity ^= bytes[i];
        for (u32 bit = 0; bit < 8; bit++) {
            parity = (parity >> 1) ^ ((parity & 1) ? 0x83 : 0);
        }
    }
    return parity;
}

// An audio subpacket is [0, lo, hi, 0, lo, hi, flags] (see encode_audio()). As the BCH code is
// linear, its parity is the xor of those of its parts: the sample's low byte and high byte, each with
// the IEC parity bits it sets in flags, and the channel status bits, which flip them.
static constexpr u32 audio_parity(u32 lo, u32 hi, u32 flags)
{
    const u8 bytes[7] = {0, (u8)lo, (u8)hi, 0, (u8)lo, (u8)hi, (u8)flags};
    return bch_parity(bytes, 7);
}
struct AudioParity final
{
    u8 lo[256];
    u8 hi[256];
};
static constinit const AudioParity __attribute__((section(".audio_slot.hdmi_tables"))) AUDIO_PARITY = [] {
    AudioParity parity = {};
    for (u32 x = 0; x < 256; x++) {
        u32 flags = (std::popcount(x) & 1) ? 0x88 : 0;
        parity.lo[x] = (u8)audio_parity(x, 0, flags);
        parity.hi[x] = (u8)audio_parity(0, x, flags);
    }
    return parity;
}();
static constexpr u32 AUDIO_STATUS_PARITY = audio_parity(0, 0, 0xCC);

// output lines before a frame's first window where core 1 takes the overlay and the palette
static constexpr u32 FRAME_SETUP_LINES = 2;

// Each kind of line has its DMA list, and the IRQ points the next line's island to its data.
enum HdmiLineKind : u8
{
    LINE_PICTURE, // of even NES lines
    LINE_PICTURE_ODD,
    LINE_BLACK, // a NES line's last row, with scanlines
    LINE_BLANK,
    LINE_VSYNC,
    LINE_DIMMED, // a NES line's last row, with dimmed scanlines (of even NES lines)
    LINE_DIMMED_ODD,
    // the RP2040's core 1 has no time to encode each line twice, so no dimmed rows
    LINE_KINDS = LINE_DIMMED + (MITE_FEATURE_DIMMED_SCANLINES ? 2 : 0),
};
// the line buffers: by NES line parity, then their dimmed copies (LINE_DIMMED's), if any
static constexpr u32 LINE_BUFFERS = MITE_FEATURE_DIMMED_SCANLINES ? 4 : 2;

// the audio samples (encoded per line, but for their header), then packets encoded at startup, the
// audio ones first
enum Island : u8
{
    ISLAND_AUDIO,
    ISLAND_AUDIO_FIRST, // of a channel status block
    ISLAND_AUDIO_INFO,
    ISLAND_CLOCK, // audio clock regeneration
    ISLAND_NULL, // while too few samples are due
    ISLAND_NULL_VSYNC,
    ISLAND_AVI,
    ISLAND_ALLM,
    ISLANDS,
};

// HDMI 1.4b 5.3.1: each with its BCH parity
struct alignas(4) Packet final
{
    u8 header[4];
    u8 subpackets[4][8];
};

// loaded by a control channel into its data channel's registers
struct HdmiDmaBlock final
{
    const volatile void* read;
    volatile void* write;
    u32 count;
    u32 ctrl;
};

} // namespace mite
