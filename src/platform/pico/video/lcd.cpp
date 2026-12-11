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

// An LCD panel over SPI, with an ILI9341 or ST7789 controller, 240x320 in portrait or 240x240,
// showing the middle 240 columns of the picture. The panel refreshes the glass from its own memory
// at its own pace, so a frame written across a refresh tears. The output sends the rows with NES
// timing from a line clock, and once per frame core 1 reads which line the panel is refreshing and
// trims the line clock to follow it, so that frames start just behind a refresh, which then outruns
// the rows. The panel timing is set once, as rewriting it disturbs the picture.
static constexpr u32 PICTURE_WIDTH = 240;
static constexpr u32 PICTURE_LEFT = (NES_WIDTH - PICTURE_WIDTH) / 2; // NES pixels cut on each side
static constexpr u32 V_TOTAL = LCD_TIMING.frame_lines;
static_assert(LCD_TIMING.picture_lines() == NES_HEIGHT);

// SPI pins: the instance alternates every 8 GPIOs, and the function repeats every 4
static constexpr bool spi_gpio(u32 gpio, u32 function)
{
    return gpio / 8 % 2 == LCD.spi && gpio % 4 == function;
}
static_assert(spi_gpio(LCD.clock, 2) && spi_gpio(LCD.out, 3), "The LCD clock and data out GPIOs must be the SCK and TX of its SPI instance");
static_assert(!SD_CARD || SD_CARD->spi != LCD.spi, "The LCD and the SD card need an SPI instance each");

// SPI mode 3 sends frames back to back, and needs no chip select between them. The SPI clock is the
// system clock divided by 4, with pixels sent in 16-bit frames and commands in bytes.
static constexpr u32 SPI_PRESCALE = 2;
static constexpr u32 SPI_CLOCK_DIVIDER = 2;
static constexpr u32 spi_format(u32 bits)
{
    return (bits - 1) << SPI_SSPCR0_DSS_LSB | SPI_SSPCR0_SPO_BITS | SPI_SSPCR0_SPH_BITS | (SPI_CLOCK_DIVIDER - 1) << SPI_SSPCR0_SCR_LSB;
}
static constexpr u32 PIXEL_FORMAT = spi_format(16);
static constexpr u32 COMMAND_FORMAT = spi_format(8);
// How far the line clock may stray from NES timing to follow the panel, in cycles per line
static constexpr s32 MAX_TRIM = 100;
// A row goes out within its line, with time left for the line IRQ to start the next one
static_assert(PICTURE_WIDTH * 16 * SPI_PRESCALE * SPI_CLOCK_DIVIDER + 500 + MAX_TRIM <= LCD_TIMING.line_cycles);
// Half a period of the clock for reads, which panels take at a few MHz
static constexpr u32 READ_HALF_CYCLES = OUTPUT_CLOCK_KHZ / 6000;

// The standard commands (MIPI DCS), which both controllers take
enum LcdCommand : u8
{
    CMD_NOP = 0x00,
    CMD_RESET = 0x01,
    CMD_ID = 0x04,
    CMD_SLEEP_OUT = 0x11,
    CMD_INVERT_ON = 0x21,
    CMD_DISPLAY_ON = 0x29,
    CMD_COLUMNS = 0x2A,
    CMD_PAGES = 0x2B,
    CMD_WRITE = 0x2C,
    CMD_MEMORY_ACCESS = 0x36,
    CMD_PIXEL_FORMAT = 0x3A,
    CMD_SCANLINE = 0x45,
};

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
static void MITE_NEVER_INLINE __attribute__((noclone)) __scratch_x("lcd") send_command(u32 command, const u8* parameters, u32 count)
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

// Sends a command and reads its reply, which follows a dummy bit. Modules without a data in pin answer
// on the data out pin, which the SPI can't receive from, so software drives the clock and reads both
// pins, the unwired one pulled low. Without a chip select, the panel takes commands again only after
// exactly the bits of the reply.
static u32 MITE_NEVER_INLINE __attribute__((noclone)) __scratch_x("lcd") read_reply(u32 command, u32 bytes)
{
    auto set_function = [](u32 gpio, gpio_function_t function) { // gpio_set_function() is in flash
        hw_write_masked(&io_bank0_hw->io[gpio].ctrl, function << IO_BANK0_GPIO0_CTRL_FUNCSEL_LSB, IO_BANK0_GPIO0_CTRL_FUNCSEL_BITS);
    };
    begin_command(command);
    // The clock idles high as in mode 3, and the panel shifts out each bit on its falling edge
    set_function(LCD.clock, GPIO_FUNC_SIO);
    set_function(LCD.out, GPIO_FUNC_SIO);
    u32 bits = 0;
    for (u32 i = 0; i <= bytes * 8; i++) {
        gpio_put(LCD.clock, false);
        busy_wait_at_least_cycles(READ_HALF_CYCLES);
        gpio_put(LCD.clock, true);
        busy_wait_at_least_cycles(READ_HALF_CYCLES);
        bits = bits << 1 | (gpio_get(LCD.in) | gpio_get(LCD.out));
    }
    gpio_put(LCD.select, true);
    set_function(LCD.clock, GPIO_FUNC_SPI);
    set_function(LCD.out, GPIO_FUNC_SPI);
    return bits & ((1u << bytes * 8) - 1);
}

// The ST7789 answers with the line latched at its previous read, so this reads twice
MITE_ALWAYS_INLINE static u32 read_scanline()
{
    read_reply(CMD_SCANLINE, 2);
    return read_reply(CMD_SCANLINE, 2) & 0x3FF;
}

// The controller, which the build names: its ID may be a factory default, and says nothing of the
// glass. A refresh scans PANEL_LINES lines (240x240 glass shows the first 240) between two porches of
// blank lines, each line taking line_clocks(setting) cycles of the panel oscillator.
enum Controller : u8
{
    ILI9341,
    ST7789,
};

static constexpr Controller CONTROLLER = MITE_LCD_CONTROLLER;
static constexpr u32 PANEL_LINES = 320;
static constexpr u32 PICTURE_TOP = MITE_LCD_OFFSET_TOP; // the panel line of row 0
static_assert(PICTURE_TOP + NES_HEIGHT <= PANEL_LINES);
static constexpr u32 MAX_PORCH = 127; // the porch registers of both controllers have 7 bits

struct PanelCommand final
{
    u8 command;
    u8 count;
    u8 parameters[15];
};

// The setup after a reset that the panel maker recommends, as most drivers use it
static constexpr PanelCommand MITE_COLD_RODATA ILI9341_SETUP[] = {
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
    {0xB6, 3, {0x08, 0x82, 0x27}}, // display function: 320 lines
    {0xF2, 1, {0x00}}, // 3-gamma off
    {0x26, 1, {0x01}}, // gamma curve 1
    {0xE0, 15, {0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00}}, // positive gamma
    {0xE1, 15, {0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F}}, // negative gamma
};

struct ControllerSpec final
{
    const PanelCommand* setup;
    u8 setup_count;
    u8 memory_access; // rows in the order of the refresh, and the color order of the modules tested
    u8 min_porch;
    u8 line_settings;
    u8 setting_clocks;
    u16 base_clocks;

    constexpr u32 line_clocks(u32 setting) const
    {
        return base_clocks + setting * setting_clocks;
    }
};

// The ILI9341 mirrors its columns and sends BGR, as the modules tested need
static constexpr ControllerSpec SPEC = CONTROLLER == ST7789
    ? ControllerSpec{.memory_access = 0x00, .min_porch = 1, .line_settings = 32, .setting_clocks = 16, .base_clocks = 250}
    : ControllerSpec{.setup = ILI9341_SETUP, .setup_count = std::size(ILI9341_SETUP), .memory_access = 0x48, .min_porch = 2, .line_settings = 16, .setting_clocks = 1, .base_clocks = 16};
static constexpr u8 MEMORY_ACCESS_BGR = 0x08;
// Lines before encoding row 0 at which core 1 takes the overlay and the palette, then syncs with the
// panel
static constexpr u32 FRAME_SETUP_LINES = 2;
static constexpr u32 SYNC_LINES = 1;
// How far before the end of the window the sync aims, in panel lines: room for its error
static constexpr u32 SYNC_MARGIN = 32;
// Room for the front porch to shrink if the panel clock drifts. Fewer blank lines would lower the lag a
// little, but made an ST7789 skip frames now and then.
static constexpr u32 PORCH_MARGIN = 30;
// The pace of the panel, in 256ths of a line that it gains on the output per frame: the most that one
// read changes it, as a read can come out low, the pace at which the front porch takes a line, and
// its limit
static constexpr s32 READ_PACE = 4;
static constexpr s32 PORCH_PACE = 384;
static constexpr s32 MAX_PACE = 512;

// The line clock: a PWM slice that no GPIO uses here
static constexpr u32 LINE_SLICE = NUM_PWM_SLICES - 1;
#if MITE_FEATURE_AUDIO_PWM
static_assert([] {
    auto slice = [](u32 gpio) { // as PWM_GPIO_SLICE_NUM() in the SDK
        return gpio < 32 ? gpio / 2 % 8 : 8 + gpio / 2 % 4;
    };
    return slice(PWM_AUDIO_GPIOS[0]) != LINE_SLICE && slice(PWM_AUDIO_GPIOS[1]) != LINE_SLICE;
}(),
    "PWM audio can't use the PWM slice of the LCD line clock");
#endif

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
    volatile s32 frame_trim; // cycles added to the average frame, to follow the panel
    u32 late_lines; // NES lines encoded too late for their row
    bool synced; // whether the panel reports its line, so that the sync can follow it
    u8 back_porch; // in lines
    u8 front_porch;
    u16 sync_target; // the line the panel should be refreshing at the sync
    u16 trim_gain; // in 256ths of a cycle per line: the trim that moves the sync by a panel line
    s32 pace; // in 256ths of a panel line per frame
};

static LcdOutput MITE_OUTPUT_BSS output;

MITE_ALWAYS_INLINE static u32 refresh_lines()
{
    return PANEL_LINES + output.back_porch + output.front_porch;
}

static void set_line_setting(u32 setting)
{
    if constexpr (CONTROLLER == ST7789) {
        const u8 frame_rate = (u8)setting; // dot inversion
        send_command(0xC6, &frame_rate, 1);
    } else {
        const u8 frame_rate[2] = {0, (u8)SPEC.line_clocks(setting)}; // undivided oscillator
        send_command(0xB1, frame_rate, 2);
    }
}

MITE_ALWAYS_INLINE static void set_panel_porches(u32 back, u32 front)
{
    if constexpr (CONTROLLER == ST7789) {
        const u8 porches[5] = {(u8)back, (u8)front, 0, 0x33, 0x33}; // idle and partial ones as after a reset
        send_command(0xB2, porches, 5);
    } else {
        const u8 porches[4] = {(u8)front, (u8)back, 0x0A, 0x14}; // horizontal ones as after a reset
        send_command(0xB5, porches, 4);
    }
}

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

// Encodes the unpacked pixels into a row.
static void MITE_NEVER_INLINE __scratch_x("lcd") encode_line(u16* out)
{
    const u8* offsets = reinterpret_cast<const u8*>(output.unpacked_pixels) + PICTURE_LEFT;
    const u8* colors = reinterpret_cast<const u8*>(output.line_colors);
    for (u32 x = 0; x < PICTURE_WIDTH; x++) {
        out[x] = static_cast<u16>(*reinterpret_cast<const u32*>(colors + offsets[x]));
    }
}

// Between frames, once the last row is out: reads which line the panel is refreshing, trims the line
// clock to match, and gets the panel ready for the next frame.
static void MITE_NEVER_INLINE __scratch_x("lcd") sync_panel()
{
    auto& o = output;
    end_pixels();
    if (o.synced) {
        s32 lines = (s32)refresh_lines();
        s32 ahead = (s32)read_scanline() - (s32)o.sync_target;
        ahead -= ahead >= lines / 2 ? lines : 0;
        ahead += ahead < -lines / 2 ? lines : 0;
        // Correct half the error each frame, and add it up slowly into the pace. Should the panel clock
        // drift so far that the pace passes PORCH_PACE, the front porch takes a line of it, at the cost
        // of a glitch.
        s32 pace = o.pace + clamp(ahead, -READ_PACE, READ_PACE);
        s32 step = (pace > PORCH_PACE) - (pace < -PORCH_PACE);
        u32 porch = o.front_porch + step;
        if (step != 0 && porch >= SPEC.min_porch && porch <= MAX_PORCH) {
            o.front_porch = (u8)porch;
            pace -= step * 256;
            set_panel_porches(o.back_porch, porch);
        }
        o.pace = clamp(pace, -MAX_PACE, MAX_PACE);
        // A shorter line makes the next sync find the panel less far ahead
        auto trim_for = [&](s32 offset) { // in 256ths of a panel line
            return -(offset * (s32)o.trim_gain >> 16);
        };
        s32 pace_trim = trim_for(o.pace);
        o.frame_trim = pace_trim * (s32)V_TOTAL;
        s32 trim = clamp(pace_trim + trim_for(ahead * 128), -MAX_TRIM, MAX_TRIM);
        pwm_set_wrap(LINE_SLICE, (u16)(LCD_TIMING.line_cycles - 1 + trim));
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

// Measures the panel clock, then sets the refresh to last as close to one frame as it can, with the
// slowest line setting that leaves the front porch room to shrink. If the panel doesn't report its
// line, it stays unsynced.
MITE_COLD static void set_refresh()
{
    auto& o = output;
    static constexpr u32 slowest = SPEC.line_settings - 1u;
    static constexpr u32 min_porch = SPEC.min_porch;
    // Times refreshes at a line setting, in ns per line, from the second wrap of the line, as the setting
    // may apply a refresh late. A read can come out a little low, so a wrap is a large drop. If the panel
    // doesn't answer, the line reads 0, and no wrap comes.
    auto measure = [&](u32 setting, u32 frames) -> u64 {
        set_line_setting(setting);
        set_panel_porches(min_porch, min_porch);
        u32 start = time_us_32();
        u32 first = 0;
        u32 wraps = 0;
        u32 last = read_scanline();
        while (wraps <= frames + 1 && time_us_32() - start < (frames + 3) * 30000) {
            u32 line = read_scanline();
            if (line + PANEL_LINES / 2 < last && wraps++ == 1) {
                first = time_us_32();
            }
            last = line;
        }
        return wraps <= frames + 1 ? 0 : (u64)(time_us_32() - first) * 1000 / (frames * (PANEL_LINES + 2 * min_porch));
    };
    u64 slowest_ns = measure(slowest, 4);
    if (slowest_ns == 0) {
        MITE_LOGE("The LCD doesn't report its line: the picture may tear");
        return;
    }
    // How many refresh lines fit in an output frame, in 256ths. The line time doesn't quite follow the
    // clocks per line, so it is measured again at the setting picked.
    static constexpr u64 FRAME_NS = (u64)LCD_TIMING.frame_cycles * 1000000 / OUTPUT_CLOCK_KHZ;
    auto frame_lines = [&](u32 setting) {
        return (s32)(FRAME_NS * 256 * SPEC.line_clocks(slowest) / (slowest_ns * SPEC.line_clocks(setting)));
    };
    u32 setting = slowest;
    while (setting > 0 && frame_lines(setting) < (s32)(PANEL_LINES + 2 * min_porch + PORCH_MARGIN) << 8) {
        setting--;
    }
    u64 line_ns = measure(setting, 8);
    s32 lines = line_ns != 0 ? (s32)(FRAME_NS * 256 / line_ns) : frame_lines(setting);
    o.front_porch = (u8)(min_porch + PORCH_MARGIN);
    o.back_porch = (u8)clamp(((lines + 128) >> 8) - (s32)(PANEL_LINES + o.front_porch), (s32)min_porch, (s32)MAX_PORCH);
    u32 total = refresh_lines();
    o.pace = clamp(lines - (s32)total * 256, -MAX_PACE, MAX_PACE);
    // The window ends where the last row goes out just before the next refresh reaches it. The refresh
    // moves (total / V_TOTAL) panel lines for each line of the output until the sync.
    o.trim_gain = (u16)(LCD_TIMING.line_cycles * 256 / total);
    o.sync_target = (u16)(o.back_porch + PICTURE_TOP + NES_HEIGHT - 1 + total * (V_TOTAL - NES_HEIGHT - SYNC_LINES) / V_TOTAL - SYNC_MARGIN);
    set_panel_porches(o.back_porch, o.front_porch);
    o.synced = true;
    MITE_LOGI("LCD lines %u ns, %u clocks each, porches %u + %u, %d/256 lines per frame to trim, sync at line %u", (uint)line_ns, (uint)SPEC.line_clocks(setting), (uint)o.back_porch, (uint)o.front_porch, (int)o.pace, (uint)o.sync_target);
}

MITE_COLD static void start_signal()
{
    auto& o = output;
    o.colors_key.colors.emphasis = 0xFF;
    o.colors_key.shade = 0xFF;
    set_line_color(SLOT_SHADOW, SHADOW_COLOR);
    set_line_color(SLOT_BLACK, 0);

    // Set up the SPI and its pins. The clock is prescaled once here, and the format divides it further.
    spi_inst_t* spi = spi_get_instance(LCD.spi);
    spi_init(spi, 1000000);
    spi_get_hw(spi)->cpsr = SPI_PRESCALE;
    set_spi_format(COMMAND_FORMAT);
    for (u32 gpio : {LCD.in, LCD.out}) { // reading 0 when the panel doesn't drive them
        gpio_init(gpio);
        gpio_pull_down(gpio);
    }
    for (u32 gpio : {LCD.clock, LCD.select, LCD.data_command, LCD.reset}) { // idle high, the clock as in mode 3
        gpio_init(gpio);
        gpio_put(gpio, true);
        gpio_set_dir(gpio, GPIO_OUT);
    }
    for (u32 gpio : {LCD.clock, LCD.out}) { // with fast edges
        gpio_set_function(gpio, GPIO_FUNC_SPI);
        gpio_set_slew_rate(gpio, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(gpio, GPIO_DRIVE_STRENGTH_8MA);
    }

    // Reset the panel with its pin, then by command for modules without one. An awake panel takes
    // commands 120 ms after each.
    gpio_put(LCD.reset, false);
    busy_wait_us(20);
    gpio_put(LCD.reset, true);
    busy_wait_ms(120);
    send_command(CMD_RESET, nullptr, 0);
    busy_wait_ms(120);
    MITE_LOGI("LCD ID %06x", (uint)read_reply(CMD_ID, 3)); // to look up a module
    for (u32 i = 0; i < SPEC.setup_count; i++) {
        send_command(SPEC.setup[i].command, SPEC.setup[i].parameters, SPEC.setup[i].count);
    }
    const u8 pixel_format = 0x55; // 16 bits per pixel
    send_command(CMD_PIXEL_FORMAT, &pixel_format, 1);
    const u8 memory_access = SPEC.memory_access ^ (MITE_LCD_SWAP_RED_BLUE ? MEMORY_ACCESS_BGR : 0);
    send_command(CMD_MEMORY_ACCESS, &memory_access, 1);
    if constexpr (MITE_LCD_INVERT_COLORS) {
        send_command(CMD_INVERT_ON, nullptr, 0);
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
    if (o.synced) {
        // Start when the first sync finds the panel on target, once the refresh has its new timing
        busy_wait_ms(30);
        u32 lines = refresh_lines();
        u32 at = (o.sync_target + lines - lines * (V_TOTAL - 1 - SYNC_LINES - NES_HEIGHT) / V_TOTAL) % lines;
        for (u32 start = time_us_32(); (read_scanline() + lines - at) % lines > 2 && time_us_32() - start < 50000;) {
        }
    }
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

MITE_COLD bool output_tear_free()
{
    while (screen.next.load(std::memory_order_acquire) == 0) { // core 1 takes scanlines after set_refresh()
        wait_for_event();
    }
    return output.synced;
}

u32 output_line_count()
{
    return output.line_count;
}

u32 output_frame_line_count()
{
    return output.frame_line_count;
}

u32 output_frame_cycles()
{
    return LCD_TIMING.frame_cycles + output.frame_trim;
}

u32 output_late_lines()
{
    return output.late_lines;
}

} // namespace mite
