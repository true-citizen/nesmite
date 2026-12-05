#include <base/log.hpp>
#include <base/mem.hpp>
#include <base/min_max.hpp>
#include <emu/palette.hpp>
#include <platform/mcu/audio/audio_output.hpp>
#include <platform/mcu/chip.hpp>
#include <platform/mcu/video/output_common.hpp>
#include <platform/pico/board.hpp>
#include <hardware/dma.h>
#include <hardware/gpio.h>
#include <hardware/irq.h>
#include <hardware/pwm.h>
#include <hardware/spi.h>
#include <hardware/sync.h>
#include <pico/multicore.h>
#include <pico/time.h>

namespace mite {

// An ILI9341 LCD, 240x320 in portrait, over SPI. It shows the middle 240 columns of the picture,
// centered vertically.
//
// The panel refreshes the glass from its own memory, at its own pace, so a frame written during a
// refresh tears where the two cross. The refresh covers 320 lines plus blanking in about a frame,
// while the rows arrive at the NES pace of 262 lines, so it always moves faster than the rows. A
// frame that starts just after the refresh has passed the top of the picture therefore never meets
// it, as long as the last row goes out before the next refresh comes around. That leaves a window of
// 8 to 14 ms in each frame.
//
// A line clock sends the rows with NES timing, and the panel follows: once per frame, core 1 reads
// which line the panel is refreshing and adjusts its blanking. Frames start late in the window, close
// to the next refresh, which then shows them sooner.
static constexpr u32 PANEL_LINES = 320;
static constexpr u32 PICTURE_WIDTH = 240;
static constexpr u32 PICTURE_LEFT = (NES_WIDTH - PICTURE_WIDTH) / 2; // NES pixels cut on each side
static constexpr u32 PICTURE_TOP = (PANEL_LINES - NES_HEIGHT) / 2;
static constexpr u32 V_TOTAL = LCD_TIMING.frame_lines;
static_assert(LCD_TIMING.picture_lines() == NES_HEIGHT);
// How many lines before it encodes row 0 core 1 takes the overlay and the palette, and then syncs
// with the panel
static constexpr u32 FRAME_SETUP_LINES = 2;
static constexpr u32 SYNC_LINES = 1;

// How many lines before the end of the window the sync aims for, in panel lines: room for its error
static constexpr u32 SYNC_MARGIN = 32;
// Each porch (the blank lines before and after the picture) takes 2 to 127 lines. The sync varies the
// front porch, which starts with enough room for the panel clock to drift either way.
static constexpr u32 MIN_PORCH = 2;
static constexpr u32 MAX_PORCH = 127;
static constexpr u32 PORCH_MARGIN = 30;
// Horizontal porches, in dots, as after a reset
static constexpr u8 H_PORCHES[2] = {0x0A, 0x14};

// SPI pins: the instance alternates every 8 GPIOs, and the function repeats every 4
static constexpr bool spi_gpio(u32 gpio, u32 function)
{
    return gpio / 8 % 2 == LCD.spi && gpio % 4 == function;
}
static_assert(spi_gpio(LCD.in, 0) && spi_gpio(LCD.clock, 2) && spi_gpio(LCD.out, 3), "The LCD clock, data out and data in GPIOs must have its SPI instance's SCK, TX and RX functions");
static_assert(!SD_CARD || SD_CARD->spi != LCD.spi, "The LCD and the SD card need an SPI instance each");

// SPI mode 3 sends frames back to back. The SPI clock is the system clock divided by 4 for pixels,
// sent in 16-bit frames, and by 64 for commands and reads, sent in bytes, as reads need a slow clock.
static constexpr u32 SPI_PRESCALE = 2;
static constexpr u32 PIXEL_CLOCK_DIVIDER = 2;
static constexpr u32 COMMAND_CLOCK_DIVIDER = 32;
static constexpr u32 spi_format(u32 bits, u32 divider)
{
    return (bits - 1) << SPI_SSPCR0_DSS_LSB | SPI_SSPCR0_SPO_BITS | SPI_SSPCR0_SPH_BITS | (divider - 1) << SPI_SSPCR0_SCR_LSB;
}
static constexpr u32 PIXEL_FORMAT = spi_format(16, PIXEL_CLOCK_DIVIDER);
static constexpr u32 COMMAND_FORMAT = spi_format(8, COMMAND_CLOCK_DIVIDER);
// A row goes out within its line, with time left for the line IRQ to start the next one
static_assert(PICTURE_WIDTH * 16 * SPI_PRESCALE * PIXEL_CLOCK_DIVIDER + 500 <= LCD_TIMING.line_cycles);

// The line clock: a PWM slice that no GPIO uses here
static constexpr u32 LINE_SLICE = NUM_PWM_SLICES - 1;
#if MITE_FEATURE_AUDIO_PWM
static_assert([] {
    auto slice = [](u32 gpio) { // as PWM_GPIO_SLICE_NUM() in the SDK
        return gpio < 32 ? gpio / 2 % 8 : 8 + gpio / 2 % 4;
    };
    return slice(PWM_AUDIO_GPIOS[0]) != LINE_SLICE && slice(PWM_AUDIO_GPIOS[1]) != LINE_SLICE;
}(),
    "PWM audio can't use the LCD's line clock slice");
#endif

enum LcdCommand : u8
{
    CMD_NOP = 0x00,
    CMD_SLEEP_OUT = 0x11,
    CMD_DISPLAY_ON = 0x29,
    CMD_COLUMNS = 0x2A,
    CMD_PAGES = 0x2B,
    CMD_WRITE = 0x2C,
    CMD_SCANLINE = 0x45,
    CMD_FRAME_RATE = 0xB1,
    CMD_PORCHES = 0xB5,
};

// The setup after a reset that the panel maker recommends, as most drivers use it
struct PanelCommand final
{
    u8 command;
    u8 count;
    u8 parameters[15];
};
static constexpr PanelCommand PANEL_SETUP[] = {
    {0xCF, 3, {0x00, 0xC1, 0x30}}, // power control B
    {0xED, 4, {0x64, 0x03, 0x12, 0x81}}, // power on sequence
    {0xE8, 3, {0x85, 0x00, 0x78}}, // driver timing A
    {0xCB, 5, {0x39, 0x2C, 0x00, 0x34, 0x02}}, // power control A
    {0xF7, 1, {0x20}}, // pump ratio
    {0xEA, 2, {0x00, 0x00}}, // driver timing B
    {0xC0, 1, {0x23}}, // power control 1
    {0xC1, 1, {0x10}}, // power control 2
    {0xC5, 2, {0x3E, 0x28}}, // VCOM control 1
    {0xC7, 1, {0x86}}, // VCOM control 2
    {0x36, 1, {0x48}}, // memory access: columns mirrored, as the panel is wired, and BGR
    {0x3A, 1, {0x55}}, // 16 bits per pixel
    {0xB6, 3, {0x08, 0x82, 0x27}}, // display function: 320 lines
    {0xF2, 1, {0x00}}, // 3-gamma off
    {0x26, 1, {0x01}}, // gamma curve 1
    {0xE0, 15, {0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00}}, // positive gamma
    {0xE1, 15, {0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F}}, // negative gamma
};

// used by core 1 and the DMA
struct LcdOutput final
{
    LineColorsKey colors_key; // first for the M0+'s short offsets
    u32 line_colors[LINE_COLORS]; // RGB565, by slot
    u32 unpacked_pixels[NES_WIDTH / 4]; // as byte offsets in line_colors
    u16 lines[2][PICTURE_WIDTH]; // the next rows to send, by NES line parity
    u32 dma_channel;
    u32 next_row; // the row that the next IRQ starts
    volatile u32 line_count; // of the line being sent
    volatile u32 frame_line_count; // line_count at row 0 of its frame
    u32 late_lines; // NES lines encoded too late for their row
    bool synced; // whether the panel reports its line, so that the sync can follow it
    u8 back_porch; // in lines
    u8 front_porch;
    u16 sync_target; // the line the panel should be refreshing at the sync
    s32 front_porch_sum; // in 256ths of a line: the porch that makes a refresh last one frame
};

static LcdOutput MITE_OUTPUT_BSS output;

MITE_ALWAYS_INLINE static void set_line_color(u32 i, u32 rgb)
{
    output.line_colors[i] = ((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F);
}

MITE_ALWAYS_INLINE static void set_line_nes_color(u32 i, u32 emphasis, u32 color, u32 brightness)
{
    set_line_color(i, dim_color(nes_color(emphasis, color), brightness));
}

} // namespace mite

#include <platform/mcu/video/output_line.inc>

namespace mite {

MITE_ALWAYS_INLINE static spi_hw_t* lcd_spi()
{
    return spi_get_hw(spi_get_instance(LCD.spi));
}

// Waits until the SPI has sent everything
MITE_ALWAYS_INLINE static void wait_for_spi()
{
    while ((lcd_spi()->sr & SPI_SSPSR_BSY_BITS) != 0) {
    }
}

// Sets the SPI frame size and clock, while the panel isn't selected
MITE_ALWAYS_INLINE static void set_spi_format(u32 format)
{
    spi_hw_t* spi = lcd_spi();
    spi->cr1 = 0;
    spi->cr0 = format;
    spi->cr1 = SPI_SSPCR1_SSE_BITS;
}

// Selects the panel and sends a command byte, with data to follow
MITE_ALWAYS_INLINE static void begin_command(u32 command)
{
    gpio_put(LCD.select, false);
    gpio_put(LCD.data_command, false);
    lcd_spi()->dr = command;
    wait_for_spi();
    gpio_put(LCD.data_command, true);
}

// Sends a command and its parameters, in the command format
MITE_ALWAYS_INLINE static void send_command(u32 command, const u8* parameters, u32 count)
{
    spi_hw_t* spi = lcd_spi();
    begin_command(command);
    for (u32 i = 0; i < count; i++) {
        while ((spi->sr & SPI_SSPSR_TNF_BITS) == 0) {
        }
        spi->dr = parameters[i];
    }
    wait_for_spi();
    gpio_put(LCD.select, true);
}

// Reads the line that the panel is refreshing, in the command format. The value follows a dummy bit.
MITE_ALWAYS_INLINE static u32 read_scanline()
{
    spi_hw_t* spi = lcd_spi();
    while ((spi->sr & SPI_SSPSR_RNE_BITS) != 0) {
        (void)spi->dr;
    }
    begin_command(CMD_SCANLINE);
    for (u32 i = 0; i < 3; i++) {
        spi->dr = 0;
    }
    wait_for_spi();
    gpio_put(LCD.select, true);
    (void)spi->dr; // received during the command
    u32 bits = spi->dr << 16;
    bits |= spi->dr << 8;
    bits |= spi->dr;
    return (bits >> 7) & 0x3FF;
}

// Selects the panel and starts writing pixels from the top of the window. The SPI stays in the pixel
// format until end_pixels(), so the command byte goes out in a 16-bit frame, after a NOP.
MITE_ALWAYS_INLINE static void begin_pixels()
{
    set_spi_format(PIXEL_FORMAT);
    static_assert(CMD_NOP == 0);
    begin_command(CMD_WRITE);
}

// Waits for the pixels to go out, then deselects the panel
MITE_ALWAYS_INLINE static void end_pixels()
{
    wait_for_spi();
    gpio_put(LCD.select, true);
    set_spi_format(COMMAND_FORMAT);
}

MITE_ALWAYS_INLINE static void set_porches()
{
    auto& o = output;
    const u8 porches[4] = {o.front_porch, o.back_porch, H_PORCHES[0], H_PORCHES[1]};
    send_command(CMD_PORCHES, porches, 4);
}

// Encodes the unpacked pixels into a row.
static void MITE_NEVER_INLINE __scratch_x("lcd") encode_line(u16* out)
{
    const u8* offsets = reinterpret_cast<const u8*>(output.unpacked_pixels) + PICTURE_LEFT;
    const u8* colors = reinterpret_cast<const u8*>(output.line_colors);
#pragma GCC unroll 4
    for (u32 x = 0; x < PICTURE_WIDTH; x++) {
        out[x] = static_cast<u16>(*reinterpret_cast<const u32*>(colors + offsets[x]));
    }
}

// Between frames, once the last row is out: reads which line the panel is refreshing, adjusts the
// front porch to match, and gets the panel ready for the next frame.
static void MITE_NEVER_INLINE __scratch_x("lcd") sync_panel()
{
    auto& o = output;
    end_pixels();
    if (o.synced) {
        s32 lines = (s32)(PANEL_LINES + o.back_porch + o.front_porch);
        s32 ahead = (s32)read_scanline() - (s32)o.sync_target;
        ahead -= ahead >= lines / 2 ? lines : 0;
        ahead += ahead < -lines / 2 ? lines : 0;
        // A longer porch slows the refresh. Correct half the error each frame, and add the error up
        // slowly, so that the panel clock drifting doesn't leave the frames off target.
        o.front_porch_sum = clamp(o.front_porch_sum + ahead, (s32)(MIN_PORCH << 8), (s32)(MAX_PORCH << 8));
        u32 porch = (u32)clamp((o.front_porch_sum >> 8) + (ahead >> 1), (s32)MIN_PORCH, (s32)MAX_PORCH);
        if (porch != o.front_porch) {
            o.front_porch = (u8)porch;
            set_porches();
        }
    }
    begin_pixels();
}

// At the start of each line: sends its row, if it has one.
MITE_IRQ_ON_CORE1 static void handle_line_irq()
{
    auto& o = output;
    pwm_clear_irq(LINE_SLICE);
    u32 row = o.next_row;
    if (row < NES_HEIGHT) {
        dma_channel_set_read_addr(o.dma_channel, o.lines[row & 1], true);
    }
    o.next_row = row + 1 == V_TOTAL ? 0 : row + 1;
    u32 line_count = o.line_count + 1;
    o.line_count = line_count;
    if (row == 0) {
        o.frame_line_count = line_count;
    }
    __sev(); // for core 1, and core 0 waiting on line_count
    audio_output_feed();
}

// Encodes each NES scanline into the row buffer for its parity while the row before it goes out.
[[noreturn]] MITE_HOT static void MITE_NEVER_INLINE __scratch_x("lcd") scanline_loop()
{
    auto& o = output;
    // zeroed inline: on the M0+, initializers would call memset, in core 0 banks
    FrameOverlay f;
    LineCells cells;
    mem_fill_aligned4(f, 0);
    mem_fill_aligned4(cells, 0);
    auto wait_for = [&](u32 line) {
        while ((s32)(o.line_count - line) < 0) {
            __wfe(); // for the line IRQ
        }
    };
    // line_count at row 0, as the output starts in the blank before it
    u32 frame_start = V_TOTAL;
    for (u32 frame = 0;; frame++, frame_start += V_TOTAL) {
        // taken a little before the first row, for its colors (all of them when the dimming changes)
        wait_for(frame_start - 1 - FRAME_SETUP_LINES);
        f.shown = std::atomic_ref(overlay.shown).load(std::memory_order_acquire);
        f.palette = screen.palette_version.load(std::memory_order_acquire);
        f.crop = screen.crop.load(std::memory_order_relaxed);
        f.row = ~0u;
        wait_for(frame_start - 1 - SYNC_LINES);
        sync_panel();
        for (u32 y = 0; y < NES_HEIGHT; y++) {
            // ahead of the row before, for its colors as written so far (checked again then)
            set_line(y, f, cells);
            u32 line = frame_start + y - 1;
            wait_for(line);
            // late (never expected): the row shows what its buffer already holds
            bool late = o.line_count != line;
            if (!late) {
                set_line(y, f, cells);
                unpack_scanline(y, f, cells);
                encode_line(o.lines[y & 1]);
            }
            o.late_lines += late ? 1 : 0;
            screen.next.store((y + 1 < NES_HEIGHT) ? ((frame << 8) | y) + 1 : (frame + 1) << 8, std::memory_order_release);
            __sev();
        }
    }
}

// Measures the panel clock, then sets the refresh to last one frame, using the most clocks per line
// (up to 31) that still leave room to shorten the front porch. If the panel doesn't report its line,
// it stays unsynced.
MITE_COLD static void set_refresh()
{
    auto& o = output;
    static constexpr u32 DEFAULT_CLOCKS = 31;
    static constexpr u32 FRAMES = 4;
    o.back_porch = MIN_PORCH;
    o.front_porch = MIN_PORCH;
    u8 frame_rate[2] = {0, DEFAULT_CLOCKS};
    send_command(CMD_FRAME_RATE, frame_rate, 2);
    set_porches();
    // Time the refresh over FRAMES wraps of the line. If the data out pin isn't wired, no wrap comes
    // within 100 ms.
    u32 start = time_us_32(), first = 0, wraps = 0, last = read_scanline();
    while (wraps <= FRAMES && time_us_32() - start < 100000) {
        u32 line = read_scanline();
        if (line < last) {
            first = wraps++ == 0 ? time_us_32() : first;
        }
        last = line;
    }
    if (wraps <= FRAMES) {
        MITE_LOGE("The LCD doesn't report its line: the picture may tear");
        return;
    }
    u64 period_ns = (u64)(time_us_32() - first) * 1000 / FRAMES;
    // how many refresh lines fit in an output frame at a given number of clocks per line
    static constexpr u64 FRAME_NS = (u64)LCD_TIMING.frame_cycles * 1000000 / OUTPUT_CLOCK_KHZ;
    auto frame_lines = [&](u32 clocks) {
        return (u32)(FRAME_NS * DEFAULT_CLOCKS * (PANEL_LINES + 2 * MIN_PORCH) / (period_ns * clocks));
    };
    u32 clocks = DEFAULT_CLOCKS;
    while (clocks > 16 && frame_lines(clocks) < PANEL_LINES + MIN_PORCH + MIN_PORCH + PORCH_MARGIN) {
        clocks--;
    }
    // put the front porch mid-range, if the back porch can take the rest
    s32 porches = clamp((s32)frame_lines(clocks) - (s32)PANEL_LINES, (s32)(2 * MIN_PORCH), (s32)(MAX_PORCH + MAX_PORCH / 2));
    o.back_porch = (u8)max((s32)MIN_PORCH, porches - (s32)(MAX_PORCH / 2));
    o.front_porch = (u8)(porches - o.back_porch);
    o.front_porch_sum = o.front_porch << 8;
    // The window ends where the last row goes out just before the next refresh reaches it. The refresh
    // moves (lines / V_TOTAL) panel lines for each line of the output, and the sync comes 2 lines
    // before row 0.
    u32 lines = PANEL_LINES + porches;
    o.sync_target = (u16)(o.back_porch + PICTURE_TOP + NES_HEIGHT - 1 + lines * (V_TOTAL - NES_HEIGHT - SYNC_LINES) / V_TOTAL - SYNC_MARGIN);
    frame_rate[1] = (u8)clocks;
    send_command(CMD_FRAME_RATE, frame_rate, 2);
    set_porches();
    o.synced = true;
    MITE_LOGI("LCD refresh %u us, now %u clocks per line, porches %u + %u, sync at line %u", (uint)(period_ns / 1000), (uint)clocks, (uint)o.back_porch, (uint)o.front_porch, (uint)o.sync_target);
}

MITE_COLD static void start_signal()
{
    auto& o = output;
    o.colors_key.colors.emphasis = 0xFF;
    o.colors_key.shade = 0xFF;
    set_line_color(SLOT_SHADOW, SHADOW_COLOR);
    set_line_color(SLOT_BLACK, 0);

    // Set up the SPI and its pins. The clock is prescaled once here, and each format divides it
    // further. The clock and data out pins get fast edges.
    spi_inst_t* spi = spi_get_instance(LCD.spi);
    spi_init(spi, 1000000);
    spi_get_hw(spi)->cpsr = SPI_PRESCALE;
    set_spi_format(COMMAND_FORMAT);
    for (u32 gpio : {LCD.clock, LCD.out, LCD.in}) {
        gpio_set_function(gpio, GPIO_FUNC_SPI);
    }
    for (u32 gpio : {LCD.clock, LCD.out}) {
        gpio_set_slew_rate(gpio, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(gpio, GPIO_DRIVE_STRENGTH_8MA);
    }
    for (u32 gpio : {LCD.select, LCD.data_command, LCD.reset}) {
        gpio_init(gpio);
        gpio_put(gpio, true);
        gpio_set_dir(gpio, GPIO_OUT);
    }

    // Reset the panel. If it was awake, it needs 120 ms before it takes commands.
    gpio_put(LCD.reset, false);
    busy_wait_us(20);
    gpio_put(LCD.reset, true);
    busy_wait_ms(120);
    for (const PanelCommand& c : PANEL_SETUP) {
        send_command(c.command, c.parameters, c.count);
    }
    send_command(CMD_SLEEP_OUT, nullptr, 0);
    busy_wait_ms(120); // to wake up
    auto set_window = [](u32 top, u32 lines) {
        const u8 columns[4] = {0, 0, 0, PICTURE_WIDTH - 1};
        const u8 pages[4] = {(u8)(top >> 8), (u8)top, (u8)((top + lines - 1) >> 8), (u8)(top + lines - 1)};
        send_command(CMD_COLUMNS, columns, 4);
        send_command(CMD_PAGES, pages, 4);
    };
    // Fill the panel with black, including around the picture
    o.dma_channel = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(o.dma_channel);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, false);
    channel_config_set_dreq(&c, spi_get_dreq(spi, true));
    static constexpr u16 BLACK = 0;
    set_window(0, PANEL_LINES);
    begin_pixels();
    dma_channel_configure(o.dma_channel, &c, &spi_get_hw(spi)->dr, &BLACK, PICTURE_WIDTH * PANEL_LINES, true);
    dma_channel_wait_for_finish_blocking(o.dma_channel);
    end_pixels();
    set_window(PICTURE_TOP, NES_HEIGHT);
    send_command(CMD_DISPLAY_ON, nullptr, 0);
    set_refresh();

    // From here, the DMA sends each row when the line IRQ points it there
    channel_config_set_read_increment(&c, true);
    dma_channel_configure(o.dma_channel, &c, &spi_get_hw(spi)->dr, o.lines[0], PICTURE_WIDTH, false);
    // Start in the first line of the blank
    o.line_count = NES_HEIGHT;
    o.next_row = NES_HEIGHT + 1;
    pwm_config config = pwm_get_default_config();
    pwm_config_set_wrap(&config, LCD_TIMING.line_cycles - 1);
    pwm_init(LINE_SLICE, &config, false);
    pwm_clear_irq(LINE_SLICE);
    pwm_set_irq_enabled(LINE_SLICE, true);
    irq_set_exclusive_handler(PWM_DEFAULT_IRQ_NUM(), handle_line_irq);
    irq_set_enabled(PWM_DEFAULT_IRQ_NUM(), true);
    pwm_set_enabled(LINE_SLICE, true);
}

static void core1_main()
{
    start_signal();
    scanline_loop();
}

MITE_COLD void output_start()
{
    output_init_screen();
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
