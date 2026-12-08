#include <base/assert.hpp>
#include <base/mem.hpp>
#include <base/min_max.hpp>
#include <emu/palette.hpp>
#include <platform/mcu/chip.hpp>
#include <platform/mcu/video/output_common.hpp>
#include <platform/pico/board.hpp>
#include <hardware/clocks.h>
#include <hardware/dma.h>
#include <hardware/gpio.h>
#include <hardware/irq.h>
#include <hardware/pll.h>
#include <hardware/structs/dma_debug.h>
#include <hardware/structs/hstx_ctrl.h>
#include <hardware/structs/hstx_fifo.h>
#include <hardware/structs/pads_bank0.h>
#include <hardware/sync.h>
#include <array>
#include <cstring>

#include <platform/pico/video/hdmi_signal.inc>

namespace mite {

// HDMI from the RP2350's HSTX, which shifts out 2 bits of each lane per cycle of its clock, and
// TMDS-encodes the pixels itself: a pixel takes 5 cycles. Its DMA stream is one word per pixel, or a
// command with its count: raw symbols (the blanking and the islands, a 10-bit symbol per lane) or RGB
// pixels. Its clock comes from the USB PLL, which leaves the system clock the same at either
// resolution.
static constexpr u32 HSTX_PIXEL_CYCLES = 5; // HSTX clock cycles per pixel (and period of its clock)
static constexpr u32 MAX_H_ACTIVE = HDMI_MODES[RESOLUTION_720P].h_active;

// TMDS data lanes (see board.cmake), and the clock, from HSTX bit 0 (GPIO 12) up
static constexpr u32 HSTX_FIRST_GPIO = 12;
static_assert(std::size(HDMI_LANE_GPIOS) == LANES);
static_assert([] {
    for (u32 gpio : {HDMI_LANE_GPIOS[0], HDMI_LANE_GPIOS[1], HDMI_LANE_GPIOS[2], HDMI_CLOCK_GPIO}) {
        if (gpio < HSTX_FIRST_GPIO || gpio + 1 >= HSTX_FIRST_GPIO + 8) {
            return false;
        }
    }
    return true;
}(),
    "HDMI from the HSTX needs all its GPIOs in 12-19");

// Symbols, as sent by lane: a raw word holds one per lane
static constexpr u32 symbols(u32 lane0, u32 lane1, u32 lane2)
{
    return lane0 | (lane1 << 10) | (lane2 << 20);
}

// TERC4_SYMBOLS on lanes 1 and 2, for the subpackets
struct Terc4Lanes final
{
    u32 lane1[16];
    u32 lane2[16];
};
static constinit const Terc4Lanes __scratch_x("hdmi_tables") TERC4_LANES = [] {
    Terc4Lanes lanes = {};
    for (u32 i = 0; i < 16; i++) {
        lanes.lane1[i] = symbols(0, TERC4_SYMBOLS[i], 0);
        lanes.lane2[i] = symbols(0, 0, TERC4_SYMBOLS[i]);
    }
    return lanes;
}();

// HSTX command expander opcodes (RP2350 datasheet 12.11.5), | a count of output pixels
static constexpr u32 HSTX_RAW = 0x0000;
static constexpr u32 HSTX_RAW_REPEAT = 0x1000;
static constexpr u32 HSTX_TMDS = 0x2000;

// commands and their words, for a DMA block
struct Commands final
{
    u32 words[9];
    u32 count;

    // the blanking pixels [from, to), split at the hsync edges, with CTL bits by lane
    constexpr void add_control(const HdmiMode& m, u32 from, u32 to, u32 vsync, u32 ctl1 = 0, u32 ctl2 = 0)
    {
        u32 sync_start = m.h_front_porch, sync_end = m.h_front_porch + m.h_sync;
        while (from < to) {
            u32 end = from < sync_start ? min(to, sync_start) : from < sync_end ? min(to, sync_end)
                                                                                : to;
            add(HSTX_RAW_REPEAT | (end - from), symbols(CONTROL_SYMBOLS[(vsync << 1) | m.hsync_at(from)], CONTROL_SYMBOLS[ctl1], CONTROL_SYMBOLS[ctl2]));
            from = end;
        }
    }

    constexpr void add(u32 command, u32 word)
    {
        words[count++] = command;
        words[count++] = word;
    }
};

// What the DMA sends of each line before its active part, read throughout the blanking, by resolution:
// kept in scratch X with core 1's code, away from core 0
struct LineCommands final
{
    Commands heads[2]; // by vsync level: up to the island, and its command
    Commands video; // the rest, and the pixels' command
    Commands blank[2]; // by vsync level: the rest, and the blank active part's command
    u32 blank_words[2]; // by vsync level, read throughout the blank active part
    u32 black; // read throughout a black row
};
static constexpr LineCommands line_commands(const HdmiMode& m)
{
    LineCommands c = {};
    for (u32 vsync : {0, 1}) {
        Commands& head = c.heads[vsync];
        head.add_control(m, 0, m.island_start, vsync);
        head.add_control(m, m.island_start, m.island_start + PREAMBLE, vsync, 1, 1); // CTL0 and CTL2
        head.words[head.count++] = HSTX_RAW | ISLAND_WIDTH;
        c.blank[vsync].add_control(m, m.island_end(), m.h_blank(), vsync);
        c.blank[vsync].words[c.blank[vsync].count++] = HSTX_RAW | m.h_active;
        c.blank_words[vsync] = symbols(CONTROL_SYMBOLS[(vsync << 1) | m.sync_idle()], CONTROL_SYMBOLS[0], CONTROL_SYMBOLS[0]);
    }
    c.video.add_control(m, m.island_end(), m.video_lead(), m.sync_idle());
    c.video.add_control(m, m.video_lead(), m.video_lead() + PREAMBLE, m.sync_idle(), 1); // CTL0
    c.video.add(HSTX_RAW_REPEAT | GUARD_BAND, symbols(VIDEO_GUARD_SYMBOLS[0], VIDEO_GUARD_SYMBOLS[1], VIDEO_GUARD_SYMBOLS[2]));
    c.video.words[c.video.count++] = HSTX_TMDS | m.h_active;
    return c;
}
static constinit const LineCommands __scratch_x("hdmi_tables") LINE_COMMANDS[RESOLUTIONS] = {line_commands(HDMI_MODES[RESOLUTION_480P]), line_commands(HDMI_MODES[RESOLUTION_720P])};

// blocks of a line, in DMA control block order
enum HdmiBlock : u8
{
    BLOCK_HEAD,
    BLOCK_ISLAND,
    BLOCK_MID, // to the active part
    BLOCK_ACTIVE, // h_active words in every line, the IRQ as it starts
    BLOCKS,
};

static_assert(MITE_FEATURE_DIMMED_SCANLINES); // as on any RP2350

// used by core 1 and the DMA
struct HdmiOutput final
{
    LineColorsKey colors_key;
    u32 line_colors[LINE_COLORS]; // RGB of the current line's colors
    u32 dimmed_colors[LINE_COLORS]; // line_colors at half brightness, for dimmed scanlines
    u32 unpacked_pixels[NES_WIDTH / 4 + 1]; // as byte offsets in the colors, then black (for the last wide group)
    u32 lines[LINE_BUFFERS][MAX_H_ACTIVE]; // RGB rows of NES lines, with the borders
    u32 islands[ISLANDS][ISLAND_WIDTH];
    alignas(16) HdmiDmaBlock dma_lists[LINE_KINDS][BLOCKS];
    u32 data_channel;
    u32 control_channel;
    u32 next_row; // of the line after the one being sent
    volatile u32 line_count; // of the line whose active part is being sent
    volatile u32 frame_line_count; // line_count at row 0 of its frame
    u32 late_lines; // NES lines (or dimmed rows) skipped or encoded after they started showing
    u32 audio_due; // samples * the frame's lines
    u32 audio_frame; // in the channel status block
    bool audio_playing; // since the queue last reached the target
    Resolution resolution;
    HdmiMode mode;
    volatile ScanlineMode scanlines; // of the frame shown, for the IRQ
};

static HdmiOutput MITE_OUTPUT_BSS output;

MITE_ALWAYS_INLINE static const HdmiMode& mode()
{
    return output.mode;
}

// Sets color i of the line's colors to an RGB value, and of their dimmed copy.
MITE_ALWAYS_INLINE static void set_line_color(u32 i, u32 rgb)
{
    output.line_colors[i] = rgb;
    output.dimmed_colors[i] = (rgb >> 1) & 0x7F7F7F;
}

// Sets color i of the line's colors to a NES or UI color at a brightness, and of their dimmed copy.
MITE_ALWAYS_INLINE static void set_line_nes_color(u32 i, u32 emphasis, u32 color, u32 brightness)
{
    set_line_color(i, dim_color(nes_color(emphasis, color), brightness));
}

} // namespace mite

#include <platform/mcu/video/output_line.inc>

namespace mite {

// x and y mixed, with x weighing w / 256, in each of their 8-bit channels
MITE_ALWAYS_INLINE static u32 mix_colors(u32 x, u32 y, u32 w)
{
    u32 red_blue = ((x & 0xFF00FF) * w + (y & 0xFF00FF) * (256 - w)) >> 8;
    u32 green = ((x & 0xFF00) * w + (y & 0xFF00) * (256 - w)) >> 8;
    return (red_blue & 0xFF00FF) | (green & 0xFF00);
}

// In Wide, output pixel p of a group of 7 NES pixels, each WIDTH / 7 output pixels wide, shows NES
// pixel left, or where an edge between two crosses it, mixes left and the next, by the part of it
// each covers (weight / 256 for left)
struct WidePixel final
{
    u8 left;
    u16 weight;
};
template <u32 WIDTH>
static constexpr std::array<WidePixel, WIDTH> WIDE_PIXELS = [] {
    std::array<WidePixel, WIDTH> pixels = {};
    for (u32 p = 0; p < WIDTH; p++) {
        u32 left = 7 * p / WIDTH;
        u32 edge = WIDTH * (left + 1); // in sevenths of an output pixel
        pixels[p] = {(u8)left, (u16)(edge < 7 * (p + 1) ? (256 * (edge - 7 * p) + 3) / 7 : 256)};
    }
    return pixels;
}();

// Scales a line's unpacked pixels to the width of a resolution, in a set of colors, into a row:
// centered, each pixel as many output pixels wide as the line has rows, or in Wide, each group of 7
// as 8 times that (in 37 groups, the last 3 pixels black). Not cloned for either set, which scratch
// X has no room for.
template <Resolution R>
static void MITE_NEVER_INLINE __attribute__((noclone)) __scratch_x("hdmi") scale_line(const u32 (&colors)[LINE_COLORS], ScalingMode scaling, u32* row)
{
    static constexpr u32 SCALE = HDMI_MODES[R].rows_per_line;
    static constexpr u32 GROUP_WIDTH = 8 * SCALE;
    static constexpr u32 PICTURE_START[SCALING_MODES] = {(HDMI_MODES[R].h_active - SCALE * NES_WIDTH) / 2, (HDMI_MODES[R].h_active - GROUP_WIDTH * GROUPS_WIDE) / 2};
    const u8* offsets = reinterpret_cast<const u8*>(output.unpacked_pixels);
    const u8* table = reinterpret_cast<const u8*>(colors);
    auto color = [&](u32 i) MITE_LAMBDA_ALWAYS_INLINE {
        return *reinterpret_cast<const u32*>(table + offsets[i]);
    };
    u32* out = row + PICTURE_START[scaling];
    if (scaling == SCALING_PIXEL_PERFECT) {
        for (const u8* end = offsets + NES_WIDTH; offsets != end; offsets += 4, out += 4 * SCALE) {
#pragma GCC unroll 12
            for (u32 i = 0; i < 4 * SCALE; i++) {
                out[i] = color(i / SCALE);
            }
        }
    } else {
        for (const u8* end = offsets + GROUPS_WIDE * 7; offsets != end; offsets += 7, out += GROUP_WIDTH) {
            u32 pixels[7];
#pragma GCC unroll 7
            for (u32 k = 0; k < 7; k++) {
                pixels[k] = color(k);
            }
#pragma GCC unroll 24
            for (u32 p = 0; p < GROUP_WIDTH; p++) {
                const WidePixel& w = WIDE_PIXELS<GROUP_WIDTH>[p];
                out[p] = w.weight == 256 ? pixels[w.left] : mix_colors(pixels[w.left], pixels[min(w.left + 1, 6)], w.weight);
            }
        }
    }
}

// At the output's resolution
MITE_ALWAYS_INLINE static void scale_line(const u32 (&colors)[LINE_COLORS], ScalingMode scaling, u32* row)
{
    if (output.resolution == RESOLUTION_720P) {
        scale_line<RESOLUTION_720P>(colors, scaling, row);
    } else {
        scale_line<RESOLUTION_480P>(colors, scaling, row);
    }
}

// Encodes line y, with the overlay cells over it, scaled to the output width, into the row of its
// parity.
static void MITE_NEVER_INLINE __scratch_x("hdmi") encode_scanline(u32 y, const FrameOverlay& f, const LineCells& cells)
{
    auto& o = output;
    unpack_scanline(y, f, cells);
    scale_line(o.line_colors, f.scaling, o.lines[y & 1]);
}

// Black around the picture, in all rows: in chunks, which stay inline (a memset would be a call into
// core 0's code banks)
MITE_ALWAYS_INLINE static void clear_lines()
{
    for (auto& line : output.lines) {
#pragma GCC unroll 1
        for (u32 i = 0; i < MAX_H_ACTIVE; i += 8) {
            mem_fill_aligned4(*reinterpret_cast<u32(*)[8]>(line + i), 0);
        }
    }
}

// an island's symbols, a word of 3 per pixel
using IslandSymbols = u32[ISLAND_WIDTH];

// HDMI 1.4b 5.2.3: lane 0 carries the syncs, a header bit, and whether past the packet's first pixel,
// between guard bands (as lanes 1 and 2).
MITE_COLD static void encode_header(const Packet& packet, u32 vsync, IslandSymbols& island)
{
    u32 sync = (vsync << 1) | mode().island_hsync();
    u32 guard = symbols(TERC4_SYMBOLS[0xC | sync], ISLAND_GUARD_SYMBOL, ISLAND_GUARD_SYMBOL);
    for (u32 i = 0; i < GUARD_BAND; i++) {
        island[i] = guard;
        island[ISLAND_WIDTH - 1 - i] = guard;
    }
    u32 header;
    memcpy(&header, packet.header, 4);
    for (u32 i = 0; i < PACKET_WIDTH; i++) {
        island[GUARD_BAND + i] = TERC4_SYMBOLS[((i != 0) << 3) | ((header >> i & 1) << 2) | sync];
    }
}

// Lanes 1 and 2 carry a bit of each subpacket per pixel: a byte of each per 4 pixels. Bit b of
// subpacket s, at bit 8s + b, moves to bit 4n + s for nibble n = ((b & 3) << 1) | (b >> 2): pixel j
// of the 4 takes its even bits on lane 1 from nibble ((j & 1) << 2) | (j >> 1), its odd bits on lane
// 2 from the one 2 above. The pixels at byte + copy get them as well.
MITE_ALWAYS_INLINE static void encode_subpacket_byte(const Packet& packet, u32 byte, IslandSymbols& island, u32 copy = 0)
{
    // swaps the bits at mask with those delta above
    auto swap_bits = [](u32 x, u32 delta, u32 mask) {
        u32 t = ((x >> delta) ^ x) & mask;
        return x ^ t ^ (t << delta);
    };
    const auto& s = packet.subpackets;
    u32 bits = s[0][byte] | (s[1][byte] << 8) | (s[2][byte] << 16) | (s[3][byte] << 24);
    bits = swap_bits(swap_bits(bits, 7, 0x00AA00AA), 14, 0x0000CCCC);
    u32* pixels = island + GUARD_BAND + 4 * byte;
    for (u32 j = 0; j < 4; j++) {
        u32 n = ((j & 1) << 2) | (j >> 1);
        u32 lanes = TERC4_LANES.lane1[(bits >> (4 * n)) & 0xF] | TERC4_LANES.lane2[(bits >> (4 * n + 8)) & 0xF];
        pixels[j] = (pixels[j] & 0x3FF) | lanes;
        pixels[j + 4 * copy] = (pixels[j + 4 * copy] & 0x3FF) | lanes;
    }
}

} // namespace mite

#include <platform/pico/video/hdmi_output.inc>

namespace mite {

// At the start of each line's active part: once the DMA is in it, points the control channel to the
// next line.
MITE_IRQ_ON_CORE1 static void handle_dma_irq()
{
    auto& o = output;
    dma_hw->ints0 = 1u << o.data_channel;
    // in the line's last block (no other is as long)
    while (dma_debug_hw->ch[o.data_channel].dbg_tcr != o.mode.h_active) {
        tight_loop_contents();
    }
    start_next_line([&](HdmiLineKind kind, Island island) MITE_LAMBDA_ALWAYS_INLINE {
        auto& list = o.dma_lists[kind];
        list[BLOCK_ISLAND].read = o.islands[island];
        dma_hw->ch[o.control_channel].read_addr = reinterpret_cast<uintptr_t>(list);
    });
}

MITE_COLD static void start_signal()
{
    auto& o = output;
    o.resolution = output_resolution;
    o.mode = HDMI_MODES[o.resolution];
    const HdmiMode& m = o.mode;
    prepare_signal();

    // The HSTX, off while set up: from the USB PLL, which run() left to it, TMDS-encoding a 0x00RRGGBB
    // word per pixel (blue on lane 0), or sending a raw word of 3 symbols, each shifted out 2 bits per
    // cycle (5 cycles per pixel, and per period of the clock)
    hstx_ctrl_hw->csr = 0;
    u32 hstx_khz = m.pixel_khz * HSTX_PIXEL_CYCLES;
    uint vco_hz, post_div1, post_div2;
    // the system PLL's settings, as for any PLL with its reference divider
    [[maybe_unused]] bool reachable = check_sys_clock_khz(hstx_khz, &vco_hz, &post_div1, &post_div2);
    MITE_ASSERT(reachable);
    pll_init(pll_usb, PLL_SYS_REFDIV, vco_hz, post_div1, post_div2);
    clock_configure_undivided(clk_hstx, 0, CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB, hstx_khz * 1000);
    hstx_ctrl_hw->expand_tmds = (7 << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB) | (16 << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB) | (7 << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB) | (8 << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB) | (7 << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB);
    hstx_ctrl_hw->expand_shift = (1 << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB) | (1 << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB);
    // each pair P then N, inverted (or N then P)
    auto connect_pair = [](u32 gpio, u32 bits) {
        hstx_ctrl_hw->bit[gpio - HSTX_FIRST_GPIO] = bits | (HDMI_SWAPPED_PAIRS ? HSTX_CTRL_BIT0_INV_BITS : 0);
        hstx_ctrl_hw->bit[gpio + 1 - HSTX_FIRST_GPIO] = bits | (HDMI_SWAPPED_PAIRS ? 0 : HSTX_CTRL_BIT0_INV_BITS);
    };
    for (u32 lane = 0; lane < LANES; lane++) {
        connect_pair(HDMI_LANE_GPIOS[lane], ((10 * lane) << HSTX_CTRL_BIT0_SEL_P_LSB) | ((10 * lane + 1) << HSTX_CTRL_BIT0_SEL_N_LSB));
    }
    connect_pair(HDMI_CLOCK_GPIO, HSTX_CTRL_BIT0_CLK_BITS);

    // A data channel feeds the HSTX and chains to a control channel, which loads the next block of the
    // line into it. The IRQ at the start of the active part points the control channel to the next
    // line.
    o.data_channel = dma_claim_unused_channel(true);
    o.control_channel = dma_claim_unused_channel(true);
    for (u32 kind = 0; kind < LINE_KINDS; kind++) {
        auto block = [&](const volatile void* read, u32 words, bool increment, bool irq) {
            dma_channel_config c = dma_channel_get_default_config(o.data_channel);
            channel_config_set_read_increment(&c, increment);
            channel_config_set_write_increment(&c, false);
            channel_config_set_dreq(&c, DREQ_HSTX);
            channel_config_set_chain_to(&c, o.control_channel);
            channel_config_set_irq_quiet(&c, !irq);
            channel_config_set_high_priority(&c, true);
            return HdmiDmaBlock{read, &hstx_fifo_hw->fifo, words, channel_config_get_ctrl_value(&c)};
        };
        u32 vsync = (kind == LINE_VSYNC) ? m.sync_active : m.sync_idle();
        auto& list = o.dma_lists[kind];
        const auto& c = LINE_COMMANDS[o.resolution];
        list[BLOCK_HEAD] = block(c.heads[vsync].words, c.heads[vsync].count, true, false);
        list[BLOCK_ISLAND] = block(o.islands[ISLAND_AVI], ISLAND_WIDTH, true, false); // the first line's
        if (kind == LINE_BLANK || kind == LINE_VSYNC) {
            list[BLOCK_MID] = block(c.blank[vsync].words, c.blank[vsync].count, true, true);
            list[BLOCK_ACTIVE] = block(&c.blank_words[vsync], m.h_active, false, false);
        } else {
            list[BLOCK_MID] = block(c.video.words, c.video.count, true, true);
            if (kind == LINE_BLACK) {
                list[BLOCK_ACTIVE] = block(&c.black, m.h_active, false, false);
            } else {
                u32 buffer = kind <= LINE_PICTURE_ODD ? kind : 2 + kind - LINE_DIMMED;
                list[BLOCK_ACTIVE] = block(o.lines[buffer], m.h_active, true, false);
            }
        }
    }

    // starting with the first line of the vertical blank
    o.line_count = m.v_active - 1;
    o.frame_line_count = 0;
    o.next_row = m.v_active + 1;
    dma_channel_config c = dma_channel_get_default_config(o.control_channel);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, 4); // the 4 registers of a block
    channel_config_set_irq_quiet(&c, true);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(o.control_channel, &c, &dma_hw->ch[o.data_channel].read_addr, o.dma_lists[LINE_BLANK], 4, false);
    dma_hw->ints0 = 1u << o.data_channel;
    dma_channel_set_irq0_enabled(o.data_channel, true);
    irq_set_exclusive_handler(DMA_IRQ_0, handle_dma_irq);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_start_channel_mask(1u << o.control_channel);
    while (!(hstx_fifo_hw->stat & HSTX_FIFO_STAT_FULL_BITS)) {
        tight_loop_contents();
    }
    hstx_ctrl_hw->csr = HSTX_CTRL_CSR_EN_BITS | HSTX_CTRL_CSR_EXPAND_EN_BITS | (HSTX_PIXEL_CYCLES << HSTX_CTRL_CSR_CLKDIV_LSB) | (HSTX_PIXEL_CYCLES << HSTX_CTRL_CSR_N_SHIFTS_LSB) | (2 << HSTX_CTRL_CSR_SHIFT_LSB);

    // The pins, once the signal runs, input disabled, fast slew for a steadier signal: 2 mA is enough
    // at 480p, 720p (744 Mb/s) needs 12 mA.
    u32 drive = o.resolution == RESOLUTION_720P ? PADS_BANK0_GPIO0_DRIVE_VALUE_12MA : PADS_BANK0_GPIO0_DRIVE_VALUE_2MA;
    u32 pad_bits = (drive << PADS_BANK0_GPIO0_DRIVE_LSB) | PADS_BANK0_GPIO0_SLEWFAST_BITS;
    for (u32 gpio : {HDMI_LANE_GPIOS[0], HDMI_LANE_GPIOS[1], HDMI_LANE_GPIOS[2], HDMI_CLOCK_GPIO}) {
        for (u32 pin = gpio; pin <= gpio + 1; pin++) {
            gpio_set_function(pin, GPIO_FUNC_HSTX);
            hw_write_masked(&pads_bank0_hw->io[pin], pad_bits, PADS_BANK0_GPIO0_DRIVE_BITS | PADS_BANK0_GPIO0_SLEWFAST_BITS | PADS_BANK0_GPIO0_IE_BITS);
        }
    }
}

MITE_COLD static void stop_signal()
{
    auto& o = output;
    // The IRQ first: the DMA runs on through the line lists, and the handler would wait for an active
    // part that never comes. Then the control channel, or it would restart the data channel.
    irq_set_enabled(DMA_IRQ_0, false);
    for (u32 channel : {o.control_channel, o.data_channel}) {
        dma_channel_cleanup(channel);
        dma_channel_unclaim(channel);
    }
    // the FIFO drained, or its words would go out ahead of the next signal
    while (!(hstx_fifo_hw->stat & HSTX_FIFO_STAT_EMPTY_BITS)) {
        tight_loop_contents();
    }
    hstx_ctrl_hw->csr = 0;
}

} // namespace mite
