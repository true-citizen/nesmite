#include <emu/palette.hpp>
#include <platform/mcu/audio/audio_output.hpp>
#include <platform/mcu/chip.hpp>
#include <platform/mcu/video/composite_signal.hpp>
#include <platform/mcu/video/output_common.hpp>
#include <platform/pico/board.hpp>
#include <composite.pio.h>
#include <hardware/dma.h>
#include <hardware/gpio.h>
#include <hardware/irq.h>
#include <hardware/pio.h>
#include <hardware/structs/dma_debug.h>
#include <hardware/sync.h>
#include <pico/multicore.h>
#include <iterator>

namespace mite {

// NTSC composite, 240p, timed as the NES: a dot is 4 samples at 6 times the subcarrier, one DMA word.
// A line's slot, that of its first word of burst and pixels, says where those words fall in the
// subcarrier's cycle (see composite_signal.hpp).
static constexpr u32 H_FRONT_PORCH = 9;
static constexpr u32 H_SYNC = 25;
static constexpr u32 H_BREEZEWAY = 4;
static constexpr u32 H_BURST = 15;
static constexpr u32 H_BACK_PORCH = 6;
static constexpr u32 H_LEFT_BORDER = 15;
static constexpr u32 H_ACTIVE = 256;
static constexpr u32 H_RIGHT_BORDER = 11;
static constexpr u32 H_TOTAL = H_FRONT_PORCH + H_SYNC + H_BREEZEWAY + H_BURST + H_BACK_PORCH + H_LEFT_BORDER + H_ACTIVE + H_RIGHT_BORDER;
static constexpr u32 V_ACTIVE = 240;
static constexpr u32 V_FRONT_PORCH = 5;
static constexpr u32 V_SYNC = 3;
static constexpr u32 V_TOTAL = 262;
static constexpr u32 V_SYNC_WORDS = 318; // of a vertical sync line's sync, from where it's due
static constexpr u32 V_SYNC_TAIL_WORDS = H_TOTAL - V_SYNC_WORDS; // the rest of that line
static_assert(H_TOTAL * 4 * 88 / CYCLE_SAMPLES == COMPOSITE_TIMING.line_cycles);
static_assert(V_TOTAL == COMPOSITE_TIMING.frame_lines && V_ACTIVE == COMPOSITE_TIMING.picture_lines() && V_ACTIVE == NES_HEIGHT);
// frames average 2 samples short, by the dot that most games skip
static_assert((H_TOTAL * 4 * V_TOTAL - 2) * 88 / CYCLE_SAMPLES == COMPOSITE_TIMING.frame_cycles);
static_assert((H_BURST + H_BACK_PORCH + H_LEFT_BORDER) % SLOTS == 0);

// the slot of the line after one, H_TOTAL words on (no division on the M0+)
static_assert(H_TOTAL % SLOTS == 2);
MITE_ALWAYS_INLINE static u32 next_line_slot(u32 slot)
{
    return slot == 0 ? 2 : slot - 1;
}

// The slot of a word after one, and of a line after a line a word short
static_assert((H_TOTAL - 1) % SLOTS == 1);
MITE_ALWAYS_INLINE static u32 next_word_slot(u32 slot)
{
    return slot == SLOTS - 1 ? 0 : slot + 1;
}

// Read when colors change: kept with core 1's code
static constexpr DacTable __scratch_x("composite_tables") DAC = dac_table(COMPOSITE_RESISTORS);
static_assert([] {
    for (u32 code = 1; code < DAC_CODES; code++) {
        if (DAC.levels[code] <= DAC.levels[code - 1]) {
            return false;
        }
    }
    return true;
}());
static_assert((u32)DAC.levels[DAC_CODES - 1] >> DAC_COARSE_SHIFT < DAC_COARSE_SIZE);
static_assert([] {
    for (u32 code = 1; code < DAC_CODES; code++) {
        if (DAC.midpoints[code + 1] - DAC.midpoints[code] <= 1 << DAC_COARSE_SHIFT) {
            return false;
        }
    }
    return true;
}());
// the sync and blanking, read by the DMA throughout the blanking: away from core 0
static constinit const u32 __scratch_x("composite_tables") SYNC_WORD = DAC.sync * 0x01010101u;
static constinit const u32 __scratch_x("composite_tables") BLANK_WORD = DAC.blank * 0x01010101u;
// Read when colors change, as DAC
static constexpr PpuTable __scratch_x("composite_tables") PPU = ppu_table();

static constexpr u32 VIDEO_SM = 0;
// The PIO's window of 32 GPIOs (from 0, or 16 on the RP2350) that holds the DAC GPIOs
static constexpr u32 PIO_GPIO_BASE = COMPOSITE_GPIO_BASE + DAC_BITS <= 32 ? 0 : 16;
static_assert(COMPOSITE_GPIO_BASE + DAC_BITS <= PIO_GPIO_BASE + 32);
// output lines before a frame's first window where core 1 takes the overlay and the palette
static constexpr u32 FRAME_SETUP_LINES = 2;

// segments of a line, in DMA control block order, from the sync
enum CompositeSegment : u8
{
    SEGMENT_SYNC,
    SEGMENT_BREEZEWAY,
    SEGMENT_BURST,
    SEGMENT_BACK_PORCH, // with the left border
    SEGMENT_ACTIVE,
    SEGMENT_FRONT_PORCH, // with the right border, and all that follows the IRQ
    SEGMENTS,
};

enum CompositeLineKind : u8
{
    LINE_PICTURE, // of even NES lines
    LINE_PICTURE_ODD,
    LINE_BLANK,
    LINE_BLANK_SHORT, // an odd frame's last line, a word short where the game skips the dot
    LINE_VSYNC, // its sync, then the rest
    LINE_KINDS,
};

// loaded by the control channel into the data channel's registers
struct CompositeDmaBlock final
{
    const volatile void* read;
    volatile void* write;
    u32 count;
    u32 ctrl;
};

// used by core 1 and the DMA
struct CompositeOutput final
{
    LineColorsKey colors_key; // first for the M0+'s short offsets
    u32 slot_colors[SLOTS][LINE_COLORS]; // the words of the current line's colors, by slot
    u32 unpacked_pixels[H_ACTIVE / 4 + 1]; // as byte offsets in a slot's colors
    u32 lines[2][H_ACTIVE]; // the next lines to show, by NES line parity
    u32 bursts[SLOTS][H_BURST];
    CompositeDmaBlock dma_lists[LINE_KINDS][SEGMENTS];
    u32 data_channel;
    u32 control_channel;
    u32 next_row; // of the line after the one being sent
    u32 next_slot; // of the line at next_row
    bool odd_frame; // of the line set up last
    volatile u32 frame_slot; // of the next frame's first line, set with its last line before
    volatile u32 line_count; // of the line being sent, or if past its active part, the next
    volatile u32 frame_line_count; // line_count at row 0 of its frame
    u32 late_lines; // NES lines encoded after they started showing
#ifdef MITE_LIGHT_GUN_LED
    // whether the next lines light the LED in front of the light gun, by NES line parity: it stands
    // in for a CRT under a gun aimed at the whole screen, so that every shot hits
    volatile bool bright_lines[2];
#endif
};

static CompositeOutput MITE_OUTPUT_BSS output;

// Sets color i of slot_colors. Out of line, as its encoding takes the most code here.
static void MITE_NEVER_INLINE __attribute__((noclone)) __scratch_x("output") set_line_signal(u32 i, const ColorSignal& color)
{
    SlotWords words = cycle_words(DAC, color);
    for (u32 slot = 0; slot < SLOTS; slot++) {
        output.slot_colors[slot][i] = words.words[slot];
    }
}

// Sets color i of slot_colors to an RGB value.
MITE_ALWAYS_INLINE static void set_line_color(u32 i, u32 rgb)
{
    set_line_signal(i, color_signal(rgb));
}

// Sets color i of slot_colors to a NES or UI color at a brightness.
MITE_ALWAYS_INLINE static void set_line_nes_color(u32 i, u32 emphasis, u32 color, u32 brightness)
{
    if (color < NES_COLORS && selected_nes_palette == PALETTE_NES_SIGNAL) {
        set_line_signal(i, nes_color_signal(PPU, emphasis, color, brightness));
    } else {
        set_line_color(i, dim_color(nes_color(emphasis, color), brightness));
    }
}

} // namespace mite

#include <platform/mcu/video/output_line.inc>

namespace mite {

// Encodes a line's pixels, the first in a slot, into a line buffer.
static void MITE_NEVER_INLINE __scratch_x("composite") encode_line(const u8* pixels, u32 slot, u32* out)
{
    auto& o = output;
    u32 slot1 = next_word_slot(slot);
    const u8* colors0 = reinterpret_cast<const u8*>(o.slot_colors[slot]);
    const u8* colors1 = reinterpret_cast<const u8*>(o.slot_colors[slot1]);
    const u8* colors2 = reinterpret_cast<const u8*>(o.slot_colors[next_word_slot(slot1)]);
    auto load = [&](const u8* colors, u32 offset) MITE_LAMBDA_ALWAYS_INLINE {
        return *reinterpret_cast<const u32*>(colors + offset);
    };
    static_assert(H_ACTIVE % SLOTS == 1);
    const u8* end = pixels + H_ACTIVE - 1;
    for (; pixels != end; pixels += SLOTS, out += SLOTS) {
        out[0] = load(colors0, pixels[0]);
        out[1] = load(colors1, pixels[1]);
        out[2] = load(colors2, pixels[2]);
    }
    out[0] = load(colors0, pixels[0]);
}

#ifdef MITE_LIGHT_GUN_LED
// Whether the unpacked line has a pixel the light gun sees as light
MITE_ALWAYS_INLINE static bool line_bright()
{
    auto& o = output;
    u32 bright = 0; // by color index
    for (u32 i = 0; i < 32; i++) {
        bright |= (light_gun_sees(o.colors_key.colors.colors[i]) ? 1u : 0) << i;
    }
    if (bright == 0) {
        return false;
    }
    const u8* pixels = reinterpret_cast<const u8*>(o.unpacked_pixels);
    for (u32 x = 0; x < NES_WIDTH; x++) {
        u32 i = pixels[x] >> 2;
        if (i < 32 && (bright >> i & 1) != 0) {
            return true;
        }
    }
    return false;
}
#endif

// At the end of each line's active part (or the sync of a vertical sync line), with the rest of
// the line to send: points the control channel to the next line.
MITE_IRQ_ON_CORE1 static void handle_dma_irq()
{
    auto& o = output;
    dma_hw->ints0 = 1u << o.data_channel;
    // once the control channel is done with the line's list: in its last block, the only short one
    // here
    static_assert(H_RIGHT_BORDER + H_FRONT_PORCH <= V_SYNC_TAIL_WORDS);
    while (dma_debug_hw->ch[o.data_channel].dbg_tcr > V_SYNC_TAIL_WORDS) {
        tight_loop_contents();
    }

    u32 row = o.next_row;
    if (row == 0) {
        o.odd_frame = !o.odd_frame;
    }
    bool last = row + 1 == V_TOTAL;
    bool short_line = last && o.odd_frame && screen.odd_frames_skip_dot.load(std::memory_order_relaxed);
    CompositeLineKind kind = LINE_BLANK;
    if (row < V_ACTIVE) {
        kind = (CompositeLineKind)(row & 1);
    } else if (V_ACTIVE + V_FRONT_PORCH <= row && row < V_ACTIVE + V_FRONT_PORCH + V_SYNC) {
        kind = LINE_VSYNC;
    } else if (short_line) {
        kind = LINE_BLANK_SHORT;
    }
    auto& list = o.dma_lists[kind];
    list[SEGMENT_BURST].read = o.bursts[o.next_slot]; // unused in a vertical sync line's
    dma_hw->ch[o.control_channel].read_addr = reinterpret_cast<uintptr_t>(list);
    o.next_slot = short_line ? next_word_slot(o.next_slot) : next_line_slot(o.next_slot);
    if (last) {
        o.frame_slot = o.next_slot;
    }
    o.next_row = last ? 0 : row + 1;
    u32 line_count = o.line_count + 1;
    o.line_count = line_count;
    if (row == 0) { // line_count's row, one before next_row
        o.frame_line_count = line_count;
    }
#ifdef MITE_LIGHT_GUN_LED
    // a few µs before the line's picture
    gpio_put(LIGHT_GUN_TEST_LED_GPIO, row < V_ACTIVE && o.bright_lines[row & 1]);
#endif
    __sev(); // for core 1, and core 0 waiting on line_count
    audio_output_feed();
}

// Encodes each NES scanline once the last line of its parity has been sent, into that buffer. The
// other one is shown meanwhile.
[[noreturn]] MITE_HOT static void MITE_NEVER_INLINE __scratch_x("composite") scanline_loop()
{
    auto& o = output;
    // zeroed inline: on the M0+, initializers would call memset, in core 0's banks
    FrameOverlay f;
    LineCells cells;
    mem_fill_aligned4(f, 0);
    mem_fill_aligned4(cells, 0);
    auto wait_for = [&](u32 line) {
        while ((s32)(o.line_count - line) < 0) {
            __wfe(); // for the DMA IRQ
        }
    };
    // line_count of row 0, the signal starting in the vertical blank before
    u32 frame_start = V_TOTAL;
    for (u32 frame = 0;; frame++, frame_start += V_TOTAL) {
        // taken a little before the first line's window, for its colors (all of them when the dimming
        // changes)
        wait_for(frame_start - 1 - FRAME_SETUP_LINES);
        f.shown = std::atomic_ref(overlay.shown).load(std::memory_order_acquire);
        f.palette = screen.palette_version.load(std::memory_order_acquire);
        f.crop = screen.crop.load(std::memory_order_relaxed);
        f.row = ~0u;
        u32 slot = 0;
        for (u32 y = 0; y < V_ACTIVE; y++) {
            // ahead of the line's window, for its colors as written so far (checked again in it)
            set_line(y, f, cells);
            u32 line = frame_start + y - 1;
            wait_for(line);
            if (y == 0) {
                slot = o.frame_slot; // set up with that line
            }
            // late (never expected): the line shows what its buffer holds
            if ((s32)(o.line_count - line) <= 1) {
                set_line(y, f, cells);
                unpack_scanline(y, f, cells);
#ifdef MITE_LIGHT_GUN_LED
                o.bright_lines[y & 1] = line_bright();
#endif
                encode_line(reinterpret_cast<const u8*>(o.unpacked_pixels), slot, o.lines[y & 1]);
            }
            o.late_lines += (s32)(o.line_count - line) > 1 ? 1 : 0;
            slot = next_line_slot(slot);
            screen.next.store((y + 1 < V_ACTIVE) ? ((frame << 8) | y) + 1 : (frame + 1) << 8, std::memory_order_release);
            __sev();
        }
    }
}

MITE_COLD static void start_signal()
{
    auto& o = output;

    o.colors_key.colors.emphasis = 0xFF;
    o.colors_key.shade = 0xFF;
    set_line_color(SLOT_SHADOW, SHADOW_COLOR);
    set_line_color(SLOT_BLACK, 0);
    o.unpacked_pixels[H_ACTIVE / 4] = BLACK_PIXELS;
    SlotWords burst = burst_words(DAC);
    for (u32 slot = 0; slot < SLOTS; slot++) {
        for (u32 i = 0; i < H_BURST; i++) {
            o.bursts[slot][i] = burst.words[(slot + i) % SLOTS];
        }
    }

    static constexpr u32 SM = VIDEO_SM;
    PIO pio = pio0;
    pio_set_gpio_base(pio, PIO_GPIO_BASE);
    u32 offset = pio_add_program(pio, &composite_dac_program);
    pio_sm_set_pins_with_mask64(pio, SM, (u64)DAC.blank << COMPOSITE_GPIO_BASE, (u64)(DAC_CODES - 1) << COMPOSITE_GPIO_BASE);
    pio_sm_set_consecutive_pindirs(pio, SM, COMPOSITE_GPIO_BASE, DAC_BITS, true);
    for (u32 gpio = COMPOSITE_GPIO_BASE; gpio < COMPOSITE_GPIO_BASE + DAC_BITS; gpio++) {
        pio_gpio_init(pio, gpio);
        gpio_set_drive_strength(gpio, GPIO_DRIVE_STRENGTH_12MA); // as dac_table() assumes
        gpio_set_input_enabled(gpio, false);
    }
    pio_sm_config config = composite_dac_program_get_default_config(offset);
    sm_config_set_out_pins(&config, COMPOSITE_GPIO_BASE, DAC_BITS);
    sm_config_set_out_shift(&config, true, true, 32);
    sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_TX);
    pio_sm_init(pio, SM, offset, &config);

    // The data channel feeds the state machine and chains to the control channel, which loads the next
    // block of the line into it. The IRQ points the control channel to the next line.
    o.data_channel = dma_claim_unused_channel(true);
    o.control_channel = dma_claim_unused_channel(true);
    auto block = [&](const volatile void* read, u32 words, bool increment, bool irq) {
        dma_channel_config c = dma_channel_get_default_config(o.data_channel);
        channel_config_set_read_increment(&c, increment);
        channel_config_set_write_increment(&c, false);
        channel_config_set_dreq(&c, pio_get_dreq(pio, SM, true));
        channel_config_set_chain_to(&c, o.control_channel);
        channel_config_set_irq_quiet(&c, !irq);
        channel_config_set_high_priority(&c, true);
        return CompositeDmaBlock{read, &pio->txf[SM], words, channel_config_get_ctrl_value(&c)};
    };
    for (u32 kind = 0; kind < LINE_KINDS; kind++) {
        auto& list = o.dma_lists[kind];
        if (kind == LINE_VSYNC) {
            list[0] = block(&SYNC_WORD, V_SYNC_WORDS, false, true);
            list[1] = block(&BLANK_WORD, V_SYNC_TAIL_WORDS, false, false);
            continue;
        }
        list[SEGMENT_SYNC] = block(&SYNC_WORD, H_SYNC, false, false);
        list[SEGMENT_BREEZEWAY] = block(&BLANK_WORD, H_BREEZEWAY, false, false);
        list[SEGMENT_BURST] = block(o.bursts[0], H_BURST, true, false);
        list[SEGMENT_BACK_PORCH] = block(&BLANK_WORD, H_BACK_PORCH + H_LEFT_BORDER, false, false);
        if (kind <= LINE_PICTURE_ODD) {
            list[SEGMENT_ACTIVE] = block(o.lines[kind], H_ACTIVE, true, true);
        } else {
            list[SEGMENT_ACTIVE] = block(&BLANK_WORD, H_ACTIVE, false, true);
        }
        u32 short_words = kind == LINE_BLANK_SHORT ? 1 : 0;
        list[SEGMENT_FRONT_PORCH] = block(&BLANK_WORD, H_RIGHT_BORDER + H_FRONT_PORCH - short_words, false, false);
    }

    // starting with the first line of the vertical blank
    o.line_count = V_ACTIVE;
    o.frame_line_count = 0;
    o.next_row = V_ACTIVE + 1;
    o.odd_frame = true; // the first frame is even
    // the first frame then starts at slot 0, after this one's short last line
    o.next_slot = 1;
    static_assert((1 + (V_TOTAL - V_ACTIVE - 1) * H_TOTAL - 1) % SLOTS == 0);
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
    while (!pio_sm_is_tx_fifo_full(pio, SM)) {
        tight_loop_contents();
    }
    pio_enable_sm_mask_in_sync(pio, 1u << SM); // atomic: I2S shares the register
}

static void core1_main()
{
    start_signal();
    scanline_loop();
}

MITE_COLD void output_start()
{
    output_init_screen();
#ifdef MITE_LIGHT_GUN_LED
    gpio_init(LIGHT_GUN_TEST_LED_GPIO);
    gpio_set_dir(LIGHT_GUN_TEST_LED_GPIO, GPIO_OUT);
#endif
    multicore_launch_core1(core1_main);
}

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
