#include <base/assert.hpp>
#include <base/mem.hpp>
#include <base/min_max.hpp>
#include <emu/palette.hpp>
#include <platform/mcu/chip.hpp>
#include <platform/mcu/video/output_common.hpp>
#include <platform/pico/board.hpp>
#include <hardware/dma.h>
#include <hardware/gpio.h>
#include <hardware/irq.h>
#include <hardware/pio.h>
#include <hardware/pwm.h>
#include <hardware/structs/dma_debug.h>
#include <hardware/structs/pads_bank0.h>
#include <hardware/sync.h>
#include <hdmi_pio.pio.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <initializer_list>

#include <platform/pico/video/hdmi_signal.inc>

namespace mite {

static constexpr const HdmiMode& MODE = HDMI_MODES[RESOLUTION_480P];

MITE_ALWAYS_INLINE static constexpr const HdmiMode& mode()
{
    return MODE;
}

// HDMI from PIO state machines, which shift out a bit of each lane per system clock cycle: a pixel's
// symbol takes 10 cycles, at 480p only, each island in the sync pulse. DMA words hold two symbols
// (pixels).
static_assert(MODE.pixel_khz * 10 == OUTPUT_CLOCK_KHZ && MODE.island_start == MODE.h_front_porch && MODE.island_hsync() == MODE.sync_active);
static constexpr u32 ACTIVE_WORDS = MODE.h_active / 2;
static constexpr u32 ISLAND_WORDS = ISLAND_WIDTH / 2;
static constexpr u32 LEAD_WORDS = (PREAMBLE + GUARD_BAND) / 2; // of the active part
static constexpr u32 LINE_WORDS = LEAD_WORDS + ACTIVE_WORDS;

// The NES picture, centered: NES line y shows on output rows 2y and 2y + 1. Its pixels are doubled,
// or wide, each group of 7 shown as 16 output pixels (585 wide in 37 groups, the last 3 pixels
// black).
// the first picture word in a line's active part, by scaling
static constexpr u32 PICTURE_START[SCALING_MODES] = {(ACTIVE_WORDS - NES_WIDTH) / 2, 14};
static_assert(PICTURE_START[SCALING_WIDE] + GROUPS_WIDE * 8 <= ACTIVE_WORDS);

// TMDS data lanes (see board.cmake)
static_assert(std::size(HDMI_LANE_GPIOS) == LANES);
// The PIO's window of 32 GPIOs (from 0, or 16 on the RP2350) that holds the lanes
static constexpr u32 PIO_GPIO_BASE = max(max(HDMI_LANE_GPIOS[0], HDMI_LANE_GPIOS[1]), HDMI_LANE_GPIOS[2]) + 1 < 32 ? 0 : 16;
static_assert(min(min(HDMI_LANE_GPIOS[0], HDMI_LANE_GPIOS[1]), HDMI_LANE_GPIOS[2]) >= PIO_GPIO_BASE);
static_assert(PICO_PIO_VERSION > 0 || PIO_GPIO_BASE == 0);
// On the RP2040, the clock comes from PWM, leaving room for I2S. Its phase against the data then
// varies by build, which DVI allows.
static constexpr bool PWM_CLOCK = NUM_PIOS == 2;
static constexpr u32 CLOCK_SLICE = HDMI_CLOCK_GPIO / 2 % 8;
static_assert(!PWM_CLOCK || HDMI_CLOCK_GPIO % 2 == 0, "On the RP2040, the HDMI clock's P GPIO must be even (a PWM channel A)");
#if MITE_FEATURE_AUDIO_PWM
static_assert(!PWM_CLOCK || (CLOCK_SLICE != PWM_AUDIO_GPIOS[0] / 2 % 8 && CLOCK_SLICE != PWM_AUDIO_GPIOS[1] / 2 % 8), "PWM audio can't share the HDMI clock's PWM slice");
#endif

// TERC4_SYMBOLS as the first and as the second of a word's two
struct Terc4Words final
{
    u32 first[16];
    u32 second[16];
};
static constinit const Terc4Words __scratch_x("hdmi_tables") TERC4_WORDS = [] {
    Terc4Words words = {};
    for (u32 i = 0; i < 16; i++) {
        words.first[i] = TERC4_SYMBOLS[i];
        words.second[i] = TERC4_SYMBOLS[i] << 10;
    }
    return words;
}();

// TMDS encoding (DVI 1.0, 3.2.2): the symbol of a value, after the running disparity (1s minus 0s
// sent), which it updates
static constexpr u32 tmds_symbol(u32 value, s32& disparity)
{
    u32 ones = std::popcount(value); // number of 1 bits
    u32 xnor = (ones > 4 || (ones == 4 && !(value & 1))) ? 1 : 0;
    u32 q = value & 1;
    for (u32 i = 1; i < 8; i++) {
        q |= (((value >> i) ^ (q >> (i - 1)) ^ xnor) & 1) << i;
    }
    q |= (xnor ^ 1) << 8;
    s32 balance = 2 * std::popcount(q & 0xFF) - 8; // 1s minus 0s among the 8 low bits
    bool q8 = q & 0x100;
    if (disparity == 0 || balance == 0) {
        disparity += q8 ? balance : -balance;
        return q8 ? q : 0x200 | (~q & 0xFF);
    }
    if ((disparity > 0) == (balance > 0)) {
        disparity += 2 * q8 - balance;
        return 0x200 | (q & 0x100) | (~q & 0xFF);
    }
    disparity += balance - 2 * !q8;
    return q;
}

// The symbols of a doubled pixel, by value / 2: the even value, then the odd one above (half a step
// off). From a running disparity of 0, such a pair always balances (PicoDVI's finding), in either
// order with the same symbols, so a pixel's symbols don't depend on those before it. Read only when
// colors change: kept with core 1's code.
static constinit const std::array<u32, 128> __scratch_x("hdmi_tables") TMDS_PAIRS = [] {
    std::array<u32, 128> pairs = {};
    for (u32 i = 0; i < 128; i++) {
        s32 disparity = 0;
        u32 first = tmds_symbol(2 * i, disparity);
        pairs[i] = first | (tmds_symbol(2 * i + 1, disparity) << 10);
    }
    return pairs;
}();
static_assert([] {
    for (u32 i = 0; i < 128; i++) {
        s32 disparity = 0;
        u32 even = tmds_symbol(2 * i, disparity);
        u32 odd = tmds_symbol(2 * i + 1, disparity);
        s32 reversed = 0;
        bool same = tmds_symbol(2 * i + 1, reversed) == odd && tmds_symbol(2 * i, reversed) == even;
        if (disparity != 0 || reversed != 0 || !same || std::popcount(even) + std::popcount(odd) != 10) {
            return false;
        }
    }
    return true;
}());

// A color's level in a lane, in 16 steps, kept in its lane_colors above its symbols (the PIO shifts
// out 20 bits of each word)
static constexpr u32 LEVEL_SHIFT = 28;

// A scaled picture's output pixels each show the NES pixel they fall in, but at an edge between two,
// where one mixes them (as pico-infonesPlus does): its word may then hold two colors, from an edge
// pair. Its kinds, by the eighths of its pixel x in the edge pixel.
enum EdgeKind : u8
{
    EDGE_QUARTER,
    EDGE_HALF,
    EDGE_SEVEN_EIGHTHS,
    EDGE_KINDS,
};
static constexpr u32 EDGE_WEIGHTS[EDGE_KINDS] = {2, 4, 7};
static constexpr s32 EDGE_ERROR = 5; // the most a symbol's value may be off

// The symbols of two values, each at most EDGE_ERROR off, that the encoder sends in either order from
// a running disparity of 0, which they balance (as those of a doubled pixel), or 0 if there are none.
// A display may lose the signal over symbols the encoder wouldn't send there, even if they decode.
static constexpr u32 balanced_pair(s32 first, s32 second)
{
    for (s32 error = 0; error <= EDGE_ERROR; error++) {
        for (s32 a = max(first - error, (s32)0); a <= min(first + error, (s32)255); a++) {
            for (s32 b = max(second - error, (s32)0); b <= min(second + error, (s32)255); b++) {
                s32 disparity = 0;
                u32 symbol_a = tmds_symbol((u32)a, disparity);
                u32 symbol_b = tmds_symbol((u32)b, disparity);
                s32 reversed = 0;
                if (disparity == 0 && tmds_symbol((u32)b, reversed) == symbol_b && tmds_symbol((u32)a, reversed) == symbol_a) {
                    return symbol_a | (symbol_b << 10);
                }
            }
        }
    }
    return 0;
}

// The symbols of the edge pixel, then of a pixel y, for the levels (x << 4) | y. Stored as first |
// second << 10 | first << 20, so that >> 10 swaps them.
static constexpr u32 edge_pair(u32 xy, u32 kind)
{
    s32 x = 17 * (s32)(xy >> 4);
    s32 y = 17 * (s32)(xy & 15);
    s32 weight = (s32)EDGE_WEIGHTS[kind];
    u32 pair = balanced_pair((weight * x + (8 - weight) * y + 4) / 8, y);
    return pair | ((pair & 0x3FF) << 20);
}
static_assert([] {
    for (u32 xy = 0; xy < 256; xy++) {
        for (u32 kind = 0; kind < EDGE_KINDS; kind++) {
            if (edge_pair(xy, kind) == 0) {
                return false;
            }
        }
    }
    return true;
}());

// segments of a line, in DMA control block order
enum HdmiSegment : u8
{
    SEGMENT_FRONT_PORCH,
    SEGMENT_ISLAND_PREAMBLE, // from the start of the sync pulse
    SEGMENT_ISLAND,
    SEGMENT_SYNC,
    SEGMENT_BACK_PORCH,
    SEGMENT_ACTIVE, // from the video preamble (only it and the guard band in a black row)
    SEGMENT_BLACK, // the rest of a black row's active part
    SEGMENTS,
};

// used by core 1 and the DMA
struct HdmiOutput final
{
    LineColorsKey colors_key; // first for the M0+'s short offsets
    u32 lane_colors[LANES][LINE_COLORS]; // TMDS_PAIRS of the current line's colors, with their levels
#if MITE_FEATURE_DIMMED_SCANLINES
    u32 dimmed_colors[LANES][LINE_COLORS]; // lane_colors at half brightness, for dimmed scanlines
#endif
    u32 unpacked_pixels[NES_WIDTH / 4 + 1]; // as byte offsets in a lane's colors, then black (for the last wide group)
    // edge_pair() by levels and kind, 16 bytes apart: at a lane color's level >> (LEVEL_SHIFT - 8)
    u32 edge_pairs[256][4];
    u32 lines[LINE_BUFFERS][LANES][LINE_WORDS]; // NES scanlines, after the video preamble and guard band, with the borders
    u32 islands[ISLANDS][LANES][ISLAND_WORDS];
    alignas(16) HdmiDmaBlock dma_lists[LINE_KINDS][LANES][SEGMENTS];
    u32 data_channels[LANES];
    u32 control_channels[LANES];
    u32 next_row; // of the line after the one being sent
    volatile u32 line_count; // of the line whose active part is being sent
    volatile u32 frame_line_count; // line_count at row 0 of its frame
    u32 late_lines; // NES lines (or dimmed rows) skipped or encoded after they started showing
    u32 audio_due; // samples * the frame's lines
    u32 audio_frame; // in the channel status block
    bool audio_playing; // since the queue last reached the target
    volatile ScanlineMode scanlines; // of the frame shown, for the IRQ (never dimmed on the RP2040)
};

static HdmiOutput MITE_OUTPUT_BSS output;
// CONTROL_SYMBOLS pairs, read by the DMA throughout the blanking: kept in scratch X with core 1's
// code, away from core 0
static u32 __scratch_x("hdmi_data") control_words[4];

// Sets color i of a set of lane colors to an RGB value. Blue and red send their pairs odd value
// first, opposite to green, which mostly cancels the brightness step between a pixel's halves that
// some displays showed.
MITE_ALWAYS_INLINE static void set_color(u32 (&colors)[LANES][LINE_COLORS], u32 i, u32 rgb)
{
    for (u32 lane = 0; lane < LANES; lane++) {
        u32 value = (u8)(rgb >> (8 * lane));
        u32 pair = TMDS_PAIRS[value >> 1];
        if (lane != 1) {
            pair = (pair >> 10) | ((pair & 0x3FF) << 10);
        }
        colors[lane][i] = pair | (((value * 15 + 135) >> 8) << LEVEL_SHIFT); // value / 17, rounded
    }
}

#if MITE_FEATURE_DIMMED_SCANLINES
// out of line, which keeps set_line_color()'s callers small in scratch X
static void MITE_NEVER_INLINE __scratch_x("hdmi") set_dimmed_color(u32 i, u32 rgb)
{
    set_color(output.dimmed_colors, i, (rgb >> 1) & 0x7F7F7F);
}
#endif

// Sets color i of lane_colors to an RGB value, and of dimmed_colors (if any).
MITE_ALWAYS_INLINE static void set_line_color(u32 i, u32 rgb)
{
    set_color(output.lane_colors, i, rgb);
#if MITE_FEATURE_DIMMED_SCANLINES
    set_dimmed_color(i, rgb);
#endif
}

// Sets color i of lane_colors to a NES or UI color at a brightness, and of dimmed_colors (if any).
MITE_ALWAYS_INLINE static void set_line_nes_color(u32 i, u32 emphasis, u32 color, u32 brightness)
{
    set_line_color(i, dim_color(nes_color(emphasis, color), brightness));
}

} // namespace mite

#include <platform/mcu/video/output_line.inc>

namespace mite {

// Scales a line's unpacked pixels to the output width, in a set of lane colors, into lanes. Not
// cloned for either set: scratch X has room for one copy (and with the colors fixed, the M33's loop
// predicated the edges, 20% slower than branching over the pixels that match).
static void MITE_NEVER_INLINE __attribute__((noclone)) __scratch_x("hdmi") scale_line(const u32 (&colors)[LANES][LINE_COLORS], ScalingMode scaling, u32 (&lanes)[LANES][LINE_WORDS])
{
    auto& o = output;
    const u8* offsets = reinterpret_cast<const u8*>(o.unpacked_pixels);

    // In Wide, by groups of 7 NES pixels in 16 output pixels, a word over an edge is an edge pair, unless
    // the two NES pixels match in its lane. The second half of a group mirrors the first, with swapped
    // pairs.
#ifdef __ARM_ARCH_6M__
    // A lane at a time, as three would take more than the M0+'s 8 low registers: 4 pixels at a time in
    // r0-r3, stored with one stm (5 cycles instead of 8), 32 per loop as far as ldrb offsets reach.
    // Spelled out rather than with .irp, so that GCC sees the asm's size.
#define MITE_PIXEL(k, reg) "ldrb " reg ", [%[in], #" k "]\n\tldr " reg ", [%[colors], " reg "]\n\t"
#define MITE_PIXELS(k)     MITE_PIXEL(#k, "r0") MITE_PIXEL(#k "+1", "r1") MITE_PIXEL(#k "+2", "r2") MITE_PIXEL(#k "+3", "r3") "stmia %[out]!, {r0-r3}\n\t"
    // the word at byte k over the edge between x and y: an edge pair of the kind at byte offset kind
    // (then swapped by swap), or y's pair from its out-of-line block n (before the loop, as most edges
    // in the picture are between different pixels)
    // clang-format off
#define MITE_EDGE(n, x, y, kind, k, swap) \
    "cmp " x ", " y "\n\tbeq " n "b\n\t" \
    "lsrs r2, " x ", #20\n\tlsrs r3, " y ", #24\n\tadds r2, r3\n\tadds r2, %[pairs]\n\t" \
    "ldr r2, [r2, #" kind "]\n\t" swap "str r2, [%[out], #" k "]\n" n "0:\n\t"
#define MITE_SAME(n, y, k) n ":\n\tstr " y ", [%[out], #" k "]\n\tb " n "0f\n"
#define MITE_SWAP "lsrs r2, r2, #10\n\t"
    static_assert(EDGE_QUARTER == 0 && EDGE_HALF == 1 && EDGE_SEVEN_EIGHTHS == 2);
    static_assert(LEVEL_SHIFT == 28 && sizeof(o.edge_pairs[0]) == 16);
    // clang-format on
    for (u32 lane = 0; lane < LANES; lane++) {
        const u8* in = offsets;
        u32* out = lanes[lane] + LEAD_WORDS + PICTURE_START[scaling];
        const u32* lane_colors = colors[lane];
        // clang-format off
        if (scaling == SCALING_PIXEL_PERFECT) {
            asm volatile(".syntax unified\n\t"
                         "1:\n\t"
                         MITE_PIXELS(0) MITE_PIXELS(4) MITE_PIXELS(8) MITE_PIXELS(12)
                         MITE_PIXELS(16) MITE_PIXELS(20) MITE_PIXELS(24) MITE_PIXELS(28)
                         "adds %[in], #32\n\t"
                         "cmp %[in], %[end]\n\t"
                         "bne 1b\n\t"
                         ".syntax divided"
                : [in] "+&l"(in), [out] "+&l"(out)
                : [colors] "l"(lane_colors), [end] "l"(offsets + NES_WIDTH)
                : "r0", "r1", "r2", "r3", "cc", "memory");
        } else {
            asm volatile(".syntax unified\n\t"
                         "b 0f\n"
                         MITE_SAME("1", "r1", "4") MITE_SAME("2", "r0", "8") MITE_SAME("3", "r1", "12")
                         MITE_SAME("4", "r1", "16") MITE_SAME("5", "r0", "20") MITE_SAME("6", "r1", "24")
                         "0:\n\t"
                         MITE_PIXEL("0", "r0") "str r0, [%[out], #0]\n\t"
                         MITE_PIXEL("1", "r1") MITE_EDGE("1", "r0", "r1", "0", "4", "")
                         MITE_PIXEL("2", "r0") MITE_EDGE("2", "r1", "r0", "4", "8", "")
                         MITE_PIXEL("3", "r1") MITE_EDGE("3", "r0", "r1", "8", "12", "")
                         MITE_PIXEL("4", "r0") MITE_EDGE("4", "r0", "r1", "8", "16", MITE_SWAP)
                         MITE_PIXEL("5", "r1") MITE_EDGE("5", "r1", "r0", "4", "20", MITE_SWAP)
                         MITE_PIXEL("6", "r0") MITE_EDGE("6", "r0", "r1", "0", "24", MITE_SWAP)
                         "str r0, [%[out], #28]\n\t"
                         "adds %[in], #7\n\t"
                         "adds %[out], #32\n\t"
                         "cmp %[in], %[end]\n\t"
                         "bne 0b\n\t"
                         ".syntax divided"
                : [in] "+&l"(in), [out] "+&l"(out)
                : [colors] "l"(lane_colors), [pairs] "l"(o.edge_pairs), [end] "h"(offsets + GROUPS_WIDE * 7)
                : "r0", "r1", "r2", "r3", "cc", "memory");
        }
        // clang-format on
    }
#undef MITE_SWAP
#undef MITE_SAME
#undef MITE_EDGE
#undef MITE_PIXELS
#undef MITE_PIXEL
#else
    // a pixel's pair of symbols in each lane
    struct Pairs final
    {
        u32 lane[LANES];
    };
#ifdef __riscv
    // Without indexed loads, a pixel's address in the lane 1 colors is built once, those in the
    // other lanes as offsets from it, and the stores share a base (sw offsets reach +-2047 bytes).
    const u8* colors1 = reinterpret_cast<const u8*>(colors[1]);
    static constexpr s32 LANE_BYTES = sizeof(colors[0]);
    auto load = [&](u32 offset) MITE_LAMBDA_ALWAYS_INLINE {
        const u8* column = colors1 + offset;
        return Pairs{*reinterpret_cast<const u32*>(column - LANE_BYTES), *reinterpret_cast<const u32*>(column), *reinterpret_cast<const u32*>(column + LANE_BYTES)};
    };
#else
    const u8* colors0 = reinterpret_cast<const u8*>(colors[0]);
    const u8* colors1 = reinterpret_cast<const u8*>(colors[1]);
    const u8* colors2 = reinterpret_cast<const u8*>(colors[2]);
    auto load = [&](u32 offset) MITE_LAMBDA_ALWAYS_INLINE {
        return Pairs{*reinterpret_cast<const u32*>(colors0 + offset), *reinterpret_cast<const u32*>(colors1 + offset), *reinterpret_cast<const u32*>(colors2 + offset)};
    };
#endif
    u32* out = lanes[1] + LEAD_WORDS + PICTURE_START[scaling];
    auto store = [&](u32 i, Pairs pairs) MITE_LAMBDA_ALWAYS_INLINE {
        out[i - LINE_WORDS] = pairs.lane[0];
        out[i] = pairs.lane[1];
        out[i + LINE_WORDS] = pairs.lane[2];
    };
    // the words over the edge between x and y: edge pairs of a kind (then swapped by shift), or y's
    const u8* edge_pairs = reinterpret_cast<const u8*>(o.edge_pairs);
    auto edge = [&](Pairs x, Pairs y, EdgeKind kind, u32 shift = 0) MITE_LAMBDA_ALWAYS_INLINE {
        for (u32 lane = 0; lane < LANES; lane++) {
            const u8* pairs = edge_pairs + (x.lane[lane] >> (LEVEL_SHIFT - 8)) + (y.lane[lane] >> (LEVEL_SHIFT - 4));
            u32 pair = reinterpret_cast<const u32*>(pairs)[kind] >> shift;
            y.lane[lane] = x.lane[lane] == y.lane[lane] ? y.lane[lane] : pair;
        }
        return y;
    };
    if (scaling == SCALING_PIXEL_PERFECT) {
        for (const u8* end = offsets + NES_WIDTH; offsets != end; offsets += 4, out += 4) {
            store(0, load(offsets[0]));
            store(1, load(offsets[1]));
            store(2, load(offsets[2]));
            store(3, load(offsets[3]));
        }
    } else {
        for (const u8* end = offsets + GROUPS_WIDE * 7; offsets != end; offsets += 7, out += 8) {
            Pairs a = load(offsets[0]);
            store(0, a);
            Pairs b = load(offsets[1]);
            store(1, edge(a, b, EDGE_QUARTER));
            Pairs c = load(offsets[2]);
            store(2, edge(b, c, EDGE_HALF));
            Pairs d = load(offsets[3]);
            store(3, edge(c, d, EDGE_SEVEN_EIGHTHS));
            Pairs e = load(offsets[4]);
            store(4, edge(e, d, EDGE_SEVEN_EIGHTHS, 10));
            Pairs f = load(offsets[5]);
            store(5, edge(f, e, EDGE_HALF, 10));
            Pairs g = load(offsets[6]);
            store(6, edge(g, f, EDGE_QUARTER, 10));
            store(7, g);
        }
    }
#endif
}

// Encodes line y, with the overlay cells over it, scaled to the output width, into the buffer of
// its parity.
static void MITE_NEVER_INLINE __scratch_x("hdmi") encode_scanline(u32 y, const FrameOverlay& f, const LineCells& cells)
{
    auto& o = output;
    unpack_scanline(y, f, cells);
    scale_line(o.lane_colors, f.scaling, o.lines[y & 1]);
}

// Black around the picture, in all line buffers
MITE_ALWAYS_INLINE static void clear_lines()
{
    for (auto& line : output.lines) {
        for (auto& lane : line) {
            std::fill_n(lane + LEAD_WORDS, ACTIVE_WORDS, TMDS_PAIRS[0]);
        }
    }
}

MITE_ALWAYS_INLINE static u32 terc4_pair(u32 first, u32 second)
{
    return TERC4_WORDS.first[first] | TERC4_WORDS.second[second];
}

// an island's symbols, by lane, two per word
using IslandSymbols = u32[LANES][ISLAND_WORDS];

// HDMI 1.4b 5.2.3: lane 0 carries the syncs, a header bit, and whether past the packet's first pixel,
// between guard bands (as lanes 1 and 2).
MITE_ALWAYS_INLINE static void encode_header(const Packet& packet, u32 vsync, IslandSymbols& lanes)
{
    u32 sync = (vsync << 1) | MODE.island_hsync();
    u32 guard = ISLAND_GUARD_SYMBOL | (ISLAND_GUARD_SYMBOL << 10);
    for (u32 i : {(u32)0, ISLAND_WORDS - 1}) {
        lanes[0][i] = terc4_pair(0xC | sync, 0xC | sync);
        lanes[1][i] = guard;
        lanes[2][i] = guard;
    }
    auto header_pair = [&](u32 past_first, u32 bits) {
        return terc4_pair((past_first << 3) | ((bits & 1) << 2) | sync, 8 | ((bits & 2) << 1) | sync);
    };
    u32 header_pairs[4]; // by two header bits, past the packet's first pixel
    for (u32 bits = 0; bits < 4; bits++) {
        header_pairs[bits] = header_pair(1, bits);
    }
    u32 header;
    memcpy(&header, packet.header, 4);
    lanes[0][1] = header_pair(0, header);
#pragma GCC unroll 0
    for (u32 i = 1; i < PACKET_WIDTH / 2; i++) {
        header >>= 2;
        lanes[0][1 + i] = header_pairs[header & 3];
    }
}

// Lanes 1 and 2 carry a bit of each subpacket: a byte of each per 4 pixels. Bit b of subpacket s, at
// bit 8s + b, moves to bit 4n + s for nibble n = ((b & 3) << 1) | (b >> 2), and word n of the 4 (2
// per lane) takes nibbles n and n + 4: the even bits on lane 1, the odd ones on lane 2. The words go
// to byte + copy as well.
MITE_ALWAYS_INLINE static void encode_subpacket_byte(const Packet& packet, u32 byte, IslandSymbols& lanes, u32 copy = 0)
{
    // swaps the bits at mask with those delta above
    auto swap_bits = [](u32 x, u32 delta, u32 mask) {
        u32 t = ((x >> delta) ^ x) & mask;
        return x ^ t ^ (t << delta);
    };
    const auto& s = packet.subpackets;
    u32 bits = s[0][byte] | (s[1][byte] << 8) | (s[2][byte] << 16) | (s[3][byte] << 24);
    bits = swap_bits(swap_bits(bits, 7, 0x00AA00AA), 14, 0x0000CCCC);
    u32* words = lanes[1] + 1 + 2 * byte;
    for (u32 n = 0; n < 4; n++) {
        u32 pair = terc4_pair((bits >> (4 * n)) & 0xF, (bits >> (4 * n + 16)) & 0xF);
        words[(n >> 1) * ISLAND_WORDS + (n & 1)] = pair;
        words[(n >> 1) * ISLAND_WORDS + (n & 1) + 2 * copy] = pair;
    }
}

} // namespace mite

#include <platform/pico/video/hdmi_output.inc>

namespace mite {

// At the start of each line's active part: once all lanes are in it, points their control channels
// to the next line.
MITE_IRQ_ON_CORE1 static void handle_dma_irq()
{
    auto& o = output;
    dma_hw->ints0 = 1u << o.data_channels[0];
    // in the line's last block (no other is as long)
    for (u32 lane = 0; lane < LANES; lane++) {
        for (u32 words; (words = dma_debug_hw->ch[o.data_channels[lane]].dbg_tcr) != LINE_WORDS && words != ACTIVE_WORDS;) {
            tight_loop_contents();
        }
    }
    start_next_line([&](HdmiLineKind kind, Island island) MITE_LAMBDA_ALWAYS_INLINE {
        for (u32 lane = 0; lane < LANES; lane++) {
            auto& list = o.dma_lists[kind][lane];
            list[SEGMENT_ISLAND].read = o.islands[island][lane];
            dma_hw->ch[o.control_channels[lane]].read_addr = reinterpret_cast<uintptr_t>(list);
        }
    });
}

MITE_COLD static void start_signal()
{
    auto& o = output;
    prepare_signal();

    // the video preamble and guard band before the active part (filled when the first frame starts)
    auto pair = [](u32 symbol) {
        return symbol | (symbol << 10);
    };
    // CTL0 set, by lane
    const u32 preamble[LANES] = {CONTROL_SYMBOLS[(MODE.sync_idle() << 1) | MODE.sync_idle()], CONTROL_SYMBOLS[1], CONTROL_SYMBOLS[0]};
    for (auto& line : o.lines) {
        for (u32 lane = 0; lane < LANES; lane++) {
            for (u32 i = 0; i < PREAMBLE / 2; i++) {
                line[lane][i] = pair(preamble[lane]);
            }
            line[lane][PREAMBLE / 2] = pair(VIDEO_GUARD_SYMBOLS[lane]);
        }
    }
    for (u32 xy = 0; xy < 256; xy++) {
        for (u32 kind = 0; kind < EDGE_KINDS; kind++) {
            o.edge_pairs[xy][kind] = edge_pair(xy, kind);
        }
    }
    for (u32 i = 0; i < 4; i++) {
        control_words[i] = pair(CONTROL_SYMBOLS[i]);
    }

    // serializers, then the clock
    PIO pio = pio0;
#if PICO_PIO_VERSION > 0
    pio_set_gpio_base(pio, PIO_GPIO_BASE);
#endif
    u32 offset = pio_add_program(pio, &tmds_serializer_program);
    auto configure_pad = [](u32 gpio) {
        // 2 mA, fast slew for a steadier signal, input disabled
        u32 bits = (PADS_BANK0_GPIO0_DRIVE_VALUE_2MA << PADS_BANK0_GPIO0_DRIVE_LSB) | PADS_BANK0_GPIO0_SLEWFAST_BITS;
        hw_write_masked(&pads_bank0_hw->io[gpio], bits, PADS_BANK0_GPIO0_DRIVE_BITS | PADS_BANK0_GPIO0_SLEWFAST_BITS | PADS_BANK0_GPIO0_IE_BITS);
        // inverting both lines of a pair swaps them
        if (HDMI_SWAPPED_PAIRS) {
            gpio_set_outover(gpio, GPIO_OVERRIDE_INVERT);
        }
    };
    for (u32 lane = 0; lane < LANES; lane++) {
        u32 gpio = HDMI_LANE_GPIOS[lane];
        pio_sm_set_pins_with_mask64(pio, lane, 2ull << gpio, 3ull << gpio);
        pio_sm_set_pindirs_with_mask64(pio, lane, 3ull << gpio, 3ull << gpio);
        pio_gpio_init(pio, gpio);
        pio_gpio_init(pio, gpio + 1);
        configure_pad(gpio);
        configure_pad(gpio + 1);
        pio_sm_config c = tmds_serializer_program_get_default_config(offset);
        sm_config_set_sideset_pin_base(&c, gpio);
        sm_config_set_out_shift(&c, true, true, 20);
        sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
        pio_sm_init(pio, lane, offset, &c);
    }
    if constexpr (PWM_CLOCK) {
        pwm_config c = pwm_get_default_config();
        pwm_config_set_wrap(&c, 9);
        pwm_config_set_output_polarity(&c, false, true); // N, the inverse of P
        pwm_init(CLOCK_SLICE, &c, false);
        pwm_set_both_levels(CLOCK_SLICE, 5, 5);
        for (u32 gpio = HDMI_CLOCK_GPIO; gpio <= HDMI_CLOCK_GPIO + 1; gpio++) {
            gpio_set_function(gpio, GPIO_FUNC_PWM);
            configure_pad(gpio);
        }
    } else {
        u32 clock_offset = pio_add_program(pio, &tmds_clock_program);
        pio_sm_set_pins_with_mask64(pio, LANES, 2ull << HDMI_CLOCK_GPIO, 3ull << HDMI_CLOCK_GPIO);
        pio_sm_set_pindirs_with_mask64(pio, LANES, 3ull << HDMI_CLOCK_GPIO, 3ull << HDMI_CLOCK_GPIO);
        for (u32 gpio = HDMI_CLOCK_GPIO; gpio <= HDMI_CLOCK_GPIO + 1; gpio++) {
            pio_gpio_init(pio, gpio);
            configure_pad(gpio);
        }
        pio_sm_config c = tmds_clock_program_get_default_config(clock_offset);
        sm_config_set_sideset_pin_base(&c, HDMI_CLOCK_GPIO);
        pio_sm_init(pio, LANES, clock_offset, &c);
    }

    // Per lane, a data channel feeds the serializer and chains to a control channel, which loads the
    // next block of the line into it. The IRQ at the end of the back porch points the control
    // channels to the next line.
    for (u32 lane = 0; lane < LANES; lane++) {
        o.data_channels[lane] = dma_claim_unused_channel(true);
        o.control_channels[lane] = dma_claim_unused_channel(true);
    }
    for (u32 kind = 0; kind < LINE_KINDS; kind++) {
        for (u32 lane = 0; lane < LANES; lane++) {
            auto block = [&](const volatile void* read, u32 words, bool increment, bool irq) {
                dma_channel_config c = dma_channel_get_default_config(o.data_channels[lane]);
                channel_config_set_read_increment(&c, increment);
                channel_config_set_write_increment(&c, false);
                channel_config_set_dreq(&c, pio_get_dreq(pio, lane, true));
                channel_config_set_chain_to(&c, o.control_channels[lane]);
                channel_config_set_irq_quiet(&c, !irq);
                channel_config_set_high_priority(&c, true);
                return HdmiDmaBlock{read, &pio->txf[lane], words, channel_config_get_ctrl_value(&c)};
            };
            u32 vsync = (kind == LINE_VSYNC) ? MODE.sync_active : MODE.sync_idle();
            // lanes 1 and 2 by CTL bits
            auto control = [&](u32 hsync, u32 ctl = 0) {
                return &control_words[lane == 0 ? (vsync << 1) | hsync : ctl];
            };
            auto& list = o.dma_lists[kind][lane];
            list[SEGMENT_FRONT_PORCH] = block(control(MODE.sync_idle()), MODE.h_front_porch / 2, false, false);
            list[SEGMENT_ISLAND_PREAMBLE] = block(control(MODE.sync_active, 1), PREAMBLE / 2, false, false);
            list[SEGMENT_ISLAND] = block(o.islands[ISLAND_AVI][lane], ISLAND_WORDS, true, false); // the first line's
            list[SEGMENT_SYNC] = block(control(MODE.sync_active), (MODE.h_sync - PREAMBLE - ISLAND_WIDTH) / 2, false, false);
            // the IRQ as the line's last block comes next: its active part, or the black word of a
            // black row, read throughout
            list[SEGMENT_BACK_PORCH] = block(control(MODE.sync_idle()), MODE.h_back_porch / 2 - LEAD_WORDS, false, lane == 0 && kind != LINE_BLACK);
            if (kind <= LINE_PICTURE_ODD || kind >= LINE_DIMMED) {
                u32 buffer = kind <= LINE_PICTURE_ODD ? kind : 2 + kind - LINE_DIMMED;
                list[SEGMENT_ACTIVE] = block(o.lines[buffer][lane], LINE_WORDS, true, false);
            } else if (kind == LINE_BLACK) {
                list[SEGMENT_ACTIVE] = block(o.lines[0][lane], LEAD_WORDS, true, lane == 0);
                list[SEGMENT_BLACK] = block(&TMDS_PAIRS[0], ACTIVE_WORDS, false, false);
            } else {
                list[SEGMENT_ACTIVE] = block(control(MODE.sync_idle()), LINE_WORDS, false, false);
            }
        }
    }

    // starting with the first line of the vertical blank
    o.line_count = MODE.v_active - 1;
    o.frame_line_count = 0;
    o.next_row = MODE.v_active + 1;
    for (u32 lane = 0; lane < LANES; lane++) {
        dma_channel_config c = dma_channel_get_default_config(o.control_channels[lane]);
        channel_config_set_read_increment(&c, true);
        channel_config_set_write_increment(&c, true);
        channel_config_set_ring(&c, true, 4); // the 4 registers of a block
        channel_config_set_irq_quiet(&c, true);
        channel_config_set_high_priority(&c, true);
        dma_channel_configure(o.control_channels[lane], &c, &dma_hw->ch[o.data_channels[lane]].read_addr, o.dma_lists[LINE_BLANK][lane], 4, false);
    }
    dma_hw->ints0 = 1u << o.data_channels[0];
    dma_channel_set_irq0_enabled(o.data_channels[0], true);
    irq_set_exclusive_handler(DMA_IRQ_0, handle_dma_irq);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_start_channel_mask((1u << o.control_channels[0]) | (1u << o.control_channels[1]) | (1u << o.control_channels[2]));
    for (u32 lane = 0; lane < LANES; lane++) {
        while (!pio_sm_is_tx_fifo_full(pio, lane)) {
            tight_loop_contents();
        }
    }
    pio_enable_sm_mask_in_sync(pio, (1u << (PWM_CLOCK ? LANES : LANES + 1)) - 1);
    if constexpr (PWM_CLOCK) {
        pwm_set_enabled(CLOCK_SLICE, true);
    }
}

} // namespace mite
