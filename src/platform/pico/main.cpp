#include <base/log.hpp>
#include <base/min_max.hpp>
#include <emu/emu.hpp>
#include <emu/frontend_emu.hpp>
#include <emu/memory.hpp>
#include <emu/palette.hpp>
#include <platform/common/frontend.hpp>
#include <platform/common/output_hash.hpp>
#include <platform/common/storage/data_files.hpp>
#include <platform/common/storage/fds.hpp>
#include <platform/common/storage/io.hpp>
#include <platform/common/storage/nes20_db.hpp>
#include <platform/common/storage/rom_folder.hpp>
#include <platform/mcu/audio/audio_output.hpp>
#include <platform/mcu/audio/audio_queue.hpp>
#include <platform/mcu/audio/audio_stream.hpp>
#include <platform/mcu/input/bluetooth.hpp>
#include <platform/mcu/input/gamepad.hpp>
#include <platform/mcu/storage/psram.hpp>
#include <platform/mcu/storage/rom_cache.hpp>
#include <platform/mcu/storage/storage.hpp>
#include <platform/mcu/video/fast_forward.hpp>
#include <platform/mcu/video/output.hpp>
#include <platform/pico/board.hpp>
#include <platform/pico/control.hpp>
#include <platform/pico/cycle_counter.hpp>
#include <platform/pico/host_link.hpp>
#include <platform/pico/input/nes_gamepad.hpp>
#include <platform/pico/storage/flash.hpp>
#include <platform/pico/storage/image.hpp>
#include <ui/home.hpp>
#include <ui/menu.hpp>
#include <ui/settings.hpp>
#include <hardware/clocks.h>
#include <hardware/structs/watchdog.h>
#include <hardware/structs/xip_ctrl.h>
#include <hardware/vreg.h>
#include <hardware/watchdog.h>
#include <pico/bootrom.h>
#include <pico/runtime.h>
#include <pico/stdlib.h>
#include <cstring>
#include <iterator>

namespace mite {

static constexpr u8 NO_SCANLINE = 0xFF;
// between handing the mixed audio to the output
static constexpr u8 AUDIO_LINES = 8;
// The highest speed (see MAX_SPEED), lower on the RP2040
#if PICO_RP2040
static constexpr u8 BOARD_MAX_SPEED = 3;
#else
static constexpr u8 BOARD_MAX_SPEED = MAX_SPEED;
#endif
struct App final
{
    Scanline scanline; // when not live
    Scanline* current; // the pending scanline
    OutputHash hash;
    ScanlineColors colors; // the last set, for the hash after a palette change
    u32 frame;
    u32 frame_start; // cycle_count()
    u32 lead_cycles; // from the frame's start to its first scanline, excluding stalls
    u32 stall_cycles; // spent waiting for the host or the output this frame, excluded from the timing
    u8 pending_y; // scanline written after the last frontend_get_scanline() call
    u8 controller1_state;
    u8 stick_buttons[GAMEPAD_SLOTS]; // the gamepads' directions from the left stick, last time
    u8 speed; // when live, up to as many NES frames per output frame, or 0 for half
    FastForwardTurns turns;
    OutputPacing pacing;
    bool skip_frame; // fast-forwarded, not shown
    bool hash_output;
    bool live; // with the output

    bool gamepad;
    bool light_gun_seen; // its sensor line low this frame
    u8 light_gun_frames; // left until the light gun counts as unplugged
    bool light_gun_fired; // trigger pulled since plugged in
    const Nes20DbHeader* nes20_db; // with storage, in flash if valid: for the card's ROMs
};

static App app;

// The menus, Home and the saves, apart from App, whose fields used per scanline stay within reach
struct BoardFrontend final : Frontend
{
    // Also to the output and the hash. Once the output shows a game, only in its vertical blank, so
    // that the palette doesn't tear.
    void use_settings() override;
    const char* start_game() override;
    void show_home() override;
    const char* load_entry(u32 index) override;
    void wait_for_blank() override;
#if MITE_FEATURE_HDMI_720P
    void change_resolution(Resolution resolution) override;
#endif
#if MITE_FEATURE_PICO_BOOTLOADER
    void return_to_bootloader() override;
#endif
#if MITE_FEATURE_BLUETOOTH
    void pair_bluetooth(bool on) override;
    void forget_bluetooth_pairings() override;
#endif

    bool standalone; // started at power-up, without the host
};

static BoardFrontend frontend;

// Out of finish_scanline(), whose code would otherwise vary with unrelated changes, as GCC's register
// allocation in these loops is fragile.
MITE_NEVER_INLINE static void hash_and_capture_scanline(u8 y)
{
    const Scanline& scanline = *app.current;

    if (app.hash_output) {
        app.hash.add_scanline(scanline);
    }

    auto& ctl = device_control;
    if (app.frame != ctl.capture_frame) {
        return;
    }
    for (u32 i = 0; i < 256; i++) {
        ctl.capture[i] = app.hash.argb[scanline.pixel(i)];
    }
    ctl.capture_y = y;
    u32 start = cycle_count();
    wait_for_host(STATUS_CAPTURE);
    app.stall_cycles += cycle_count() - start;
}

static void finish_scanline()
{
    if (app.pending_y == NO_SCANLINE) {
        return;
    }
    u8 y = app.pending_y;
    app.pending_y = NO_SCANLINE;
    if (app.hash_output || app.frame == device_control.capture_frame) {
        hash_and_capture_scanline(y);
    }
}

Span<const byte> frontend_get_rom_data()
{
    auto entry = reinterpret_cast<const CachedRomHeader*>(device_control.entry_addr);
    return {entry->ines_header, entry->size};
}

Span<const byte> frontend_get_fds_bios()
{
    // as Home or the host copied it
    Span<const byte> bios = {reinterpret_cast<const byte*>(FDS_BIOS_BASE), FDS_BIOS_SIZE};
    return fds_bios_known(bios) ? bios : Span<const byte>{};
}

// Each controller from its NES gamepad and its slot's USB gamepad, if connected (see
// gamepad_controller_buttons()), or controller 1 from the host's input
static u16 controller_states()
{
    if (!app.gamepad) {
        return app.controller1_state;
    }
    gamepad_update(true);
    u32 states = nes_gamepads_read();
    for (u32 player = 0; player < GAMEPAD_SLOTS; player++) {
        if (gamepad_connected(player)) {
            u32 state = gamepad_controller_buttons(gamepad_state(player), app.frame, app.stick_buttons[player]);
            states |= state << (8 * player);
        }
    }
    return (u16)states;
}

// At normal speed without extra lines, waits until the output is within lead lines
static void wait_near_output(u32 lead)
{
    if (app.live && app.pacing == OUTPUT_PACING_NEAR && emu_extra_lines() == 0) {
        u32 start = cycle_count();
        output_wait_near_line(emu_scanline(), lead);
        app.stall_cycles += cycle_count() - start;
    }
}

// The light gun in place of NES gamepad 2 (nes_gamepad.hpp). Reads wait for the output to get
// closer, as the lead adds to the display's delay.
LightGunState frontend_get_light_gun_state()
{
#ifdef MITE_LIGHT_GUN_SENSOR_GPIO
#if PICO_RP2040
    static constexpr u32 LIGHT_GUN_LEAD = 4; // heavy games need the extra line
#else
    static constexpr u32 LIGHT_GUN_LEAD = 3;
#endif
    wait_near_output(LIGHT_GUN_LEAD);
    return {.light = gpio_get(LIGHT_GUN_SENSOR_GPIO), .trigger = gpio_get(LIGHT_GUN_TRIGGER_GPIO)};
#else
    return {};
#endif
}

// with controller 1's Start shortcuts
static u16 controller_states_with_shortcuts()
{
    u16 states = controller_states();
    if (app.gamepad) {
        states = (u16)((states & ~0xFFu) | frontend.shortcuts.filter((u8)states, app.frame));
    }
    return frontend.settings.flip_ab ? flip_ab(states) : states;
}

// When the game latches them, no earlier than a scanline there would begin
u16 frontend_get_controller_states()
{
    wait_near_output(OUTPUT_NEAR_LEAD);
    return controller_states_with_shortcuts();
}

void frontend_set_colors(const ScanlineColors& colors)
{
    app.colors = colors;
    app.hash.set_colors(colors); // also for the capture
    if (app.live) {
        u32 start = cycle_count();
        output_set_colors(colors);
        app.stall_cycles += cycle_count() - start;
    }
}

// Scanline y of a frame from the emulator or Home, or nullptr if the frame isn't shown
static Scanline* begin_scanline(u8 y)
{
    finish_scanline();
    if (app.gamepad) {
        gamepad_update(false);
#ifdef MITE_LIGHT_GUN_SENSOR_GPIO
        app.light_gun_seen |= !gpio_get(LIGHT_GUN_SENSOR_GPIO);
        app.light_gun_fired |= app.light_gun_frames != 0 && gpio_get(LIGHT_GUN_TRIGGER_GPIO);
#endif
    }
    app.current = &app.scanline;
    if (y == 0) {
        app.lead_cycles = cycle_count() - app.frame_start - app.stall_cycles;
    }
    if (app.live) {
        if (app.skip_frame) {
            return nullptr;
        }
        u32 start = cycle_count();
        if (y == 0) {
            output_set_odd_frames_skip_dot(frontend.odd_frames_skip_dot());
        }
        app.current = &output_begin_scanline(y, app.pacing);
        app.stall_cycles += cycle_count() - start;
    }
    app.pending_y = y;
    return app.current;
}

static void end_frame()
{
    finish_scanline();
    if (app.gamepad) {
        gamepad_update_timers();
#ifdef MITE_LIGHT_GUN_SENSOR_GPIO
        // A light gun holds its sensor line low but for flashes, and the pull-up holds it high
        // without one: plugged in once seen low, unplugged after a second without. Only when
        // playing, so that scripted runs match the PC, which has none.
        app.light_gun_frames = app.light_gun_seen ? 60 : app.light_gun_frames - (app.light_gun_frames != 0);
        app.light_gun_seen = false;
        app.light_gun_fired &= app.light_gun_frames != 0;
        emu_set_light_gun_connected(app.light_gun_frames != 0);
#endif
    }
}

MITE_NEVER_INLINE Scanline* frontend_get_scanline(u8 y)
{
    if (app.live && y % AUDIO_LINES == 0) {
        // Rendered up to now at half speed, where the batches would double, and once the light gun
        // has fired, as its reads leave no time for a whole batch.
        bool render = app.speed == 0 || app.light_gun_fired;
        audio_stream_queue(render ? emu_audio_samples() : emu_mixed_audio_samples(), app.speed);
    }
    return begin_scanline(y);
}

// When live, the audio rate follows the output (see run()), so the audio isn't hashed.
void frontend_end_frame()
{
    end_frame();
    if (app.live) {
        audio_stream_queue(emu_audio_samples(), app.speed);
        return;
    }
    auto samples = emu_audio_samples();
    if (app.hash_output) {
        app.hash.add_audio(samples);
    }
}

// Home's line, followed by its list on the RP2040, in the cart memory
static u8* home_pixels()
{
    return reinterpret_cast<u8*>(mem_pool().begin());
}

// Home's picture, as the emulator draws a frame, which the output keeps showing
MITE_COLD static void draw_home()
{
    if (app.live) {
        output_set_picture(frontend.settings.scaling, CROP_OFF, frontend.settings.scanlines); // Home uncropped
    }
    app.pacing = OUTPUT_PACING_NEAR;
    app.skip_frame = false;
    u8* pixels = home_pixels();
    for (u32 y = 0; y < 240; y++) {
        Scanline* scanline = begin_scanline((u8)y);
        if (y % HOME_BAND_HEIGHT == 0) {
            frontend_set_colors(home_colors(y));
        }
        frontend.home.draw_line(y, pixels, frontend.settings);
        pack_scanline(pixels, *scanline, true);
    }
    end_frame();
}

// After a change of speed or a pause
MITE_COLD static void restart_turns()
{
    app.turns.restart(app.live ? output_line_count() : 0, app.speed);
}

MITE_COLD static void set_speed(u32 speed)
{
    if (app.live && speed != app.speed) {
        audio_stream_set_speed(app.speed, speed);
        app.speed = (u8)speed;
        restart_turns();
    }
}

MITE_COLD void BoardFrontend::use_settings()
{
    Frontend::use_settings();
    app.hash.set_colors(app.colors);
    if (app.live) {
        output_palette_changed();
        output_set_picture(settings.scaling, settings.crop_overscan, settings.scanlines);
    }
}

MITE_COLD const char* BoardFrontend::start_game()
{
    const char* error = Frontend::start_game();
    if (error == nullptr) {
        set_speed(1);
    }
    return error;
}

MITE_COLD void BoardFrontend::show_home()
{
    Frontend::show_home();
    if (!storage) {
        home.show_error("NO SD CARD");
    }
}

// From PSRAM, or the ROM cache, where it's copied first unless there already (rom_cache_add_file()).
// The cart memory is the buffer for the copy, and for the recent list.
MITE_COLD const char* BoardFrontend::load_entry(u32 index)
{
    home.show_status("LOADING...");
    draw_home();
    // the path first, which overwrites the list
    Span<byte> pool = mem_pool();
    auto path = reinterpret_cast<char*>(pool.begin());
    if (folder.entry_path(index, {path, RomFolder::ENTRY_PATH_SIZE}) == nullptr) {
        return "PATH TOO LONG";
    }
    Span<byte> buffer = pool.sub(RomFolder::ENTRY_PATH_SIZE);
    FileReader file;
    if (file.open(path) != IO_OK) {
        folder.update_recent(path, false, buffer);
        return "COULDN'T READ ROM";
    }
    auto entry = rom_cache_add_file(file, path, app.nes20_db, buffer);
    if (!entry) {
        MITE_LOGE("%s: %s", path, entry.error());
        return entry.error();
    }
    rom_id = cached_rom_id(*entry.value());
    import_rom_sav(rom_id, entry.value()->ines_header, path, buffer);
    if (CartConfig config; config.parse(entry.value()->ines_header) && config.disk_side_count != 0 && frontend_get_fds_bios().is_empty()) {
        // the card's BIOS (as on the PC), to flash, where the game reads it
        Span<byte> bios = buffer.sub(0, FDS_BIOS_SIZE);
        if (load_fds_bios(path, "/bios/fds-bios.rom", bios, buffer.sub(FDS_BIOS_SIZE))) {
            flash_erase(FDS_BIOS_BASE, FDS_BIOS_SIZE);
            flash_program(FDS_BIOS_BASE, bios);
            MITE_LOGI("Copied the FDS BIOS to flash at %08X", (uint)FDS_BIOS_BASE);
        }
    }
    folder.update_recent(path, true, buffer);
    device_control.entry_addr = (u32)entry.value();
    return nullptr;
}

// The menu changes the overlay, and the palette, in the output's vertical blank, so that they don't
// tear.
MITE_COLD void BoardFrontend::wait_for_blank()
{
    if (app.live) {
        output_wait_for_blank();
    }
}

// The core voltage at the output's clock, stable on the boards tested, and the highest the host may ask
// for
static constexpr u32 OUTPUT_VOLTAGE_MV = 1200;
static constexpr u32 MAX_VOLTAGE_MV = 1300;
static constexpr u32 OUTPUT_RESOLUTIONS = MITE_FEATURE_HDMI_720P ? RESOLUTIONS : 1;

#if MITE_FEATURE_HDMI_720P
MITE_COLD void BoardFrontend::change_resolution(Resolution resolution)
{
    if (app.live) {
        output_set_resolution(resolution);
    }
}
#endif

#if MITE_FEATURE_BLUETOOTH
MITE_COLD void BoardFrontend::pair_bluetooth(bool on)
{
    if (on) {
        bluetooth_start_pairing();
    } else {
        bluetooth_stop_pairing();
    }
}

MITE_COLD void BoardFrontend::forget_bluetooth_pairings()
{
    bluetooth_forget_pairings();
}
#endif

#if MITE_FEATURE_PICO_BOOTLOADER
MITE_COLD void BoardFrontend::return_to_bootloader()
{
    watchdog_hw->scratch[7] = 0xB007BACE; // pico-bootLoader's request for its menu
    watchdog_reboot(0, 0, 0);
    for (;;) {
        tight_loop_contents();
    }
}
#endif

static void run()
{
    auto& ctl = device_control;

    // Raises the voltage before the clock, giving it time to settle. Not cold: flash is out of spec
    // from the clock change until flash_set_clock(), and cold code runs from flash.
    auto setup_clocks = [&]() {
        u32 sys_clock_khz = ctl.sys_clock_khz != 0 ? ctl.sys_clock_khz : OUTPUT_CLOCK_KHZ;
        u32 voltage_mv = ctl.voltage_mv != 0 ? ctl.voltage_mv : OUTPUT_VOLTAGE_MV;
        if (OUTPUT_CLOCK_KHZ < sys_clock_khz) {
            fail("Clock above %u kHz", (uint)OUTPUT_CLOCK_KHZ);
        }
        if (app.live && sys_clock_khz != OUTPUT_CLOCK_KHZ) {
            fail("The output needs a %u kHz clock", (uint)OUTPUT_CLOCK_KHZ);
        }
        if (voltage_mv < 850 || MAX_VOLTAGE_MV < voltage_mv || voltage_mv % 50 != 0) {
            fail("Unsupported voltage %u mV", (uint)voltage_mv);
        }
        auto voltage = (vreg_voltage)((voltage_mv - 550) / 50);
        bool raise_voltage = vreg_get_voltage() < voltage;
        if (raise_voltage) {
            vreg_set_voltage(voltage);
            sleep_ms(10);
        }
        if (!set_sys_clock_khz(sys_clock_khz, false)) {
            fail("Unsupported clock %u kHz", (uint)sys_clock_khz);
        }
        ctl.sys_clock_khz = clock_get_hz(clk_sys) / 1000;
        FlashTiming timing = flash_set_clock(ctl.sys_clock_khz);
        ctl.xip_clkdiv = timing.clkdiv;
        ctl.xip_rxdelay = timing.rxdelay;
        // Under pico-bootLoader, never below the voltage it set
        if (!raise_voltage && !MITE_FEATURE_PICO_BOOTLOADER) {
            vreg_set_voltage(voltage);
        }
#if MITE_FEATURE_HDMI_720P
        // The HSTX takes the USB PLL (start_signal()). USB and the ADC move to the system PLL, at 48 MHz,
        // and the peripherals to a third of it, the most their divider takes.
        static_assert(OUTPUT_CLOCK_KHZ * 1000 % USB_CLK_HZ == 0);
        if (app.live) {
            u32 sys_hz = OUTPUT_CLOCK_KHZ * 1000;
            clock_configure_int_divider(clk_usb, 0, CLOCKS_CLK_USB_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, sys_hz, sys_hz / USB_CLK_HZ);
            clock_configure_int_divider(clk_adc, 0, CLOCKS_CLK_ADC_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, sys_hz, sys_hz / USB_CLK_HZ);
            clock_configure_int_divider(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, sys_hz, 3);
        }
#endif
#if MITE_FEATURE_LCD_VIDEO
        // The LCD needs a fast SPI clock, which divides the peripheral clock. That runs from the system
        // clock here, as the 48 MHz USB clock that the SDK picks is too slow.
        if (app.live) {
            clock_configure_undivided(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, OUTPUT_CLOCK_KHZ * 1000);
        }
#endif
    };

    // Looks up the ROM in the cache and checks it. If it's missing, reserves space for the host to
    // write it there.
    auto find_rom = [&]() MITE_COLD {
        auto& rom = const_cast<const CachedRomHeader&>(ctl.rom);
        const CachedRomHeader* found = (ctl.flags & FLAG_REWRITE_ROM) != 0 ? nullptr : rom_cache_find(rom);
        if (found) {
            ctl.entry_addr = (u32)found;
            if (!cached_rom_intact(*found)) {
                fail("ROM at %08X doesn't match its CRC", (uint)ctl.entry_addr);
            }
            return;
        }
        CartConfig config;
        if (auto parsed = config.parse_file(rom.ines_header, rom.size); !parsed) {
            fail("%s", parsed.error());
        }
        auto space = rom_cache_reserve(rom.size);
        if (!space) {
            fail("ROM too large for the cache");
        }
        ctl.entry_addr = space->addr;
        ctl.rom.extent = space->extent;
        ctl.rom.seq = space->seq;
        MITE_LOGI("ROM not in the cache");
        stop(STATUS_ROM_MISSING);
    };

    app.hash_output = (ctl.flags & FLAG_HASH_OUTPUT) != 0;
    app.live = (ctl.flags & FLAG_LIVE) != 0;
    // the same at each resolution: set before the SD card's SPI
    setup_clocks();
    // The card settings (with FLAG_SD) or the defaults, with the host's options given (not 0) over
    // them. Returns false if the card's couldn't be read.
    auto load_settings = [&]() MITE_COLD {
        // the SD card, mounted with FLAG_SD
        frontend.storage = SD_CARD.has_value() && (ctl.flags & FLAG_SD) != 0 && storage_mount();
        if (frontend.storage) {
            auto db = reinterpret_cast<const Nes20DbHeader*>(NES20_DB_BASE);
            if (db->valid(NES20_DB_SIZE)) {
                app.nes20_db = db;
            } else {
                MITE_LOGW("Ignoring the DB in flash: invalid or from another version");
            }
        }
        bool read = frontend.load_settings();
        if (app.hash_output) {
            frontend.settings.palette = PALETTE_FBX_SMOOTH; // mite_headless's: the hash covers the colors
        }
        if (ctl.overclock != 0) {
            frontend.settings.overclock_lines = (u16)min<u32>(ctl.overclock, MAX_OVERCLOCK_LINES);
            frontend.settings.overclock_in_vblank = false;
        }
        if (ctl.overclock_vblank != 0) {
            frontend.settings.overclock_lines = (u16)min<u32>(ctl.overclock_vblank, MAX_OVERCLOCK_LINES);
            frontend.settings.overclock_in_vblank = true;
        }
        if ((ctl.flags & FLAG_NO_SPRITE_LIMIT) != 0) {
            frontend.settings.sprite_limit = false;
        }
        if (ctl.scaling != 0 && ctl.scaling <= SCALING_MODES) {
            frontend.settings.scaling = (ScalingMode)(ctl.scaling - 1);
        }
        if (ctl.scanlines != 0 && ctl.scanlines <= SCANLINE_MODES) {
            frontend.settings.scanlines = (ScanlineMode)(ctl.scanlines - 1);
        }
        if (ctl.audio_output != 0 && ctl.audio_output <= AUDIO_OUTPUTS && setting_value_offered(SETTING_AUDIO_OUTPUT, ctl.audio_output - 1)) {
            frontend.settings.audio_output = (AudioOutput)(ctl.audio_output - 1);
        }
        return read;
    };
    // standalone, they choose the resolution
    bool settings_read = load_settings();
#if MITE_FEATURE_HDMI_720P
    if (frontend.standalone && settings_read) {
        ctl.resolution = frontend.settings.resolution;
    }
#endif
    if (ctl.resolution >= OUTPUT_RESOLUTIONS) {
        fail("Unsupported resolution %u", (uint)ctl.resolution);
    }
#if MITE_FEATURE_HDMI_720P
    auto resolution = (Resolution)ctl.resolution;
    output_resolution = resolution;
    frontend.settings.resolution = resolution;
    frontend.home.output_resolution = resolution;
#endif
    frontend.in_home = (ctl.flags & FLAG_HOME) != 0;
    if (!frontend.in_home) {
        find_rom();
    }
    MITE_LOGI("Running at %u kHz, XIP clkdiv %u, PSRAM %u KiB", (uint)ctl.sys_clock_khz, (uint)ctl.xip_clkdiv, (uint)(psram().size() / 1024));

    app.pending_y = NO_SCANLINE;
    app.speed = app.live ? (u8)min((u32)ctl.speed, (u32)BOARD_MAX_SPEED) : 1;
    if (app.live) {
        output_start();
    }
    app.gamepad = (ctl.flags & FLAG_GAMEPAD) != 0;
    if (app.gamepad) {
        gamepad_start(frontend.storage);
        nes_gamepads_start();
    }
    frontend.use_settings();
    u32 frames = ctl.frames;
    u32 input_count = ctl.input_count < INPUT_CAPACITY ? ctl.input_count : INPUT_CAPACITY;
    u32 next_input = 0;
    u32 input = 0;

    auto show_fast_forward_frame = [&](u32 last_cycles) {
        u32 wait_start = cycle_count();
        bool show = app.turns.show_frame(last_cycles, app.lead_cycles, app.skip_frame, app.speed);
        app.stall_cycles += cycle_count() - wait_start;
        return show;
    };
    auto open_menu = [&]() MITE_COLD {
        if (app.live) {
            audio_queue_fade_out();
        }
        frontend.wait_for_blank();
        frontend.open_menu(app.speed, BOARD_MAX_SPEED);
    };
    // A frame paused in the menu. Returns false to quit.
    auto run_menu = [&]() MITE_COLD {
        frontend.wait_for_blank();
        u8 buttons = (u8)controller_states();
        frontend.menu.tick(to_ms_since_boot(get_absolute_time()), frontend.settings);
        MenuAction action = frontend.run_menu(buttons);
        if (action == MENU_SPEED_CHANGED) {
            set_speed(frontend.menu.speed());
        }
        if (!frontend.menu.is_open()) {
            restart_turns();
        }
        // the menu's frames are left out of the cycle statistics
        app.frame_start = cycle_count();
        app.stall_cycles = 0;
        return action != MENU_QUIT;
    };
    // The Audio Out setting, between the frames of Home and of the game, so that the output plays from
    // startup. A DAC that didn't answer is told in the row of hints in Home, unless an SD card or LCD
    // error shows there, or in a toast over the game.
    auto select_audio_output = [&]() MITE_COLD {
        if (!app.live) {
            return;
        }
        if (!audio_output_select(frontend.settings.audio_output)) {
            if constexpr (MITE_FEATURE_AUDIO_HDMI) {
                frontend.settings.audio_output = AUDIO_OUTPUT_HDMI;
                frontend.save_settings();
            }
            const char* error = MITE_FEATURE_AUDIO_HDMI ? "I2S DAC DIDN'T ANSWER: SOUND ON HDMI" : "I2S DAC DIDN'T ANSWER: NO SOUND";
            if (!frontend.in_home) {
                frontend.menu.toast(error);
            } else if (!frontend.home.has_message()) {
                frontend.home.show_error(error);
            }
        }
        audio_output_set_gain(volume_gain(frontend.settings.volume()));
    };
    // A frame of Home, unless it starts a game
    auto run_home = [&]() MITE_COLD {
        select_audio_output();
#if MITE_FEATURE_BLUETOOTH
        static_assert((u32)BLUETOOTH_PAIRING_DISCONNECTED == PAIRING_DISCONNECTED);
        frontend.home.bluetooth = {bluetooth_on(), frontend.storage, (PairingStep)bluetooth_pairing(), (u8)bluetooth_gamepad_count(),
            bluetooth_pairing_name()};
#endif
        if (!frontend.run_home((u8)controller_states())) {
            draw_home();
        }
    };

#if PICO_RP2040
    frontend.home_memory = mem_pool().sub(256);
#else
    // Home's alone, and with the data: the code half of the SRAM must have room for it before the
    // RISC-V linker relaxes calls
    alignas(2) static byte home_list[64 * 1024];
    frontend.home_memory = home_list;
#endif
#if PICO_RP2040
#define MITE_BUILD "(RP2040"
#elif defined(__riscv)
#define MITE_BUILD "(RP2350 RISC-V"
#else
#define MITE_BUILD "(RP2350"
#endif
#ifdef MITE_PIO_USB
#define MITE_BUILD_USB ", PIO USB"
#else
#define MITE_BUILD_USB ""
#endif
    frontend.home.build_info = psram().is_empty() ? MITE_BUILD MITE_BUILD_USB ")" : MITE_BUILD MITE_BUILD_USB ", PSRAM)";
    // The host's ROM, from its state if given. Cold, as the state code (called only from here and
    // at the end) would be inlined into run().
    auto start_host_rom = [&]() MITE_COLD {
        frontend.rom_id = cached_rom_id(*reinterpret_cast<const CachedRomHeader*>(ctl.entry_addr));
        if (auto initialized = emu_initialize(); !initialized) {
            fail("%s", initialized.error());
        }
        frontend.power_on();
        frontend.in_home = false;
        if (ctl.from_state_size != 0) {
            HostStateReader reader;
            if (auto loaded = emu_load_state(reader); !loaded) {
                fail("%s", loaded.error());
            }
        }
    };
    if (frontend.in_home) {
        frontend.show_home();
        if (!settings_read) {
            frontend.home.show_error("COULDN'T READ SD CARD");
        }
        if (!output_tear_free() && !frontend.home.has_message()) {
            frontend.home.show_error("LCD CAN'T SYNC: MAY TEAR");
        }
    } else {
        start_host_rom();
    }

    // Start+Down and Up, between frames: the stall is left out of the timing
    auto quick_save = [&](u32 shortcut) MITE_COLD {
        u32 start = cycle_count();
        if ((shortcut & GAMEPAD_DOWN) != 0) {
            frontend.quick_save();
        }
        if ((shortcut & GAMEPAD_UP) != 0) {
            frontend.quick_load();
        }
        app.stall_cycles += cycle_count() - start;
    };
    // Over the running game, the toast changes once the output isn't taking its lines, so that it
    // doesn't tear.
    auto tick_toasts = [&](u32 now_ms) MITE_COLD {
        if (app.live) {
            u32 start = cycle_count();
            output_wait_outside_lines(TOAST_FIRST_ROW * CELL_HEIGHT, (TOAST_FIRST_ROW + TOAST_ROWS) * CELL_HEIGHT);
            app.stall_cycles += cycle_count() - start;
        }
        frontend.menu.tick(now_ms, frontend.settings);
    };

    u64 total_cycles = 0;
    u32 min_cycles = ~0u;
    u32 max_cycles = 0;
    u32 cycles = 0;
    u32 frames_shown = 0;
    u32 frames_paused = 0;
    // A NES frame at the speed set
    auto run_frame = [&] {
        select_audio_output();
        if (app.live) {
            output_set_extra_lines(app.speed <= 1 ? emu_extra_lines() : 0);
        }
        if (app.live && app.speed <= 1) {
            // half speed plays a frame's sound over two output frames, an octave lower
            emu_set_audio_rate(app.speed == 1 ? audio_queue_rate() : audio_queue_rate() / 2);
        } else if (app.live) {
            emu_set_audio_rate(OUTPUT_AUDIO_RATE);
        }
        app.pacing = app.speed == 0 ? OUTPUT_PACING_HALF : app.speed == 1 ? OUTPUT_PACING_NEAR
                                                                          : OUTPUT_PACING_AHEAD;
        app.skip_frame = app.speed > 1 && !show_fast_forward_frame(cycles);
        emu_run_frame();
    };
    xip_ctrl_hw->ctr_acc = 0;
    xip_ctrl_hw->ctr_hit = 0;
    u32 start_lines = app.live ? output_line_count() : 0;
    restart_turns();
    app.frame_start = cycle_count();
    for (app.frame = 0; app.frame < frames && ctl.command != COMMAND_STOP; app.frame++) {
        u32 previous_input = input;
        if (next_input < input_count && (ctl.input[next_input] >> INPUT_FRAME_SHIFT) == app.frame) {
            input = ctl.input[next_input++];
            app.controller1_state = (u8)input;
        }
        bool menu_pressed = !frontend.in_home && (input & ~previous_input & INPUT_MENU) != 0;
        if (app.gamepad && !frontend.menu.is_open() && !frontend.in_home) {
            // also read when the game doesn't, for the Start shortcuts
            controller_states_with_shortcuts();
            u32 shortcut = frontend.shortcuts.take_triggered();
            menu_pressed |= (shortcut & GAMEPAD_SELECT) != 0;
            if ((shortcut & (GAMEPAD_DOWN | GAMEPAD_UP)) != 0) {
                quick_save(shortcut);
            }
            u32 speed = app.speed;
            if ((shortcut & GAMEPAD_RIGHT) != 0 && speed < BOARD_MAX_SPEED) {
                speed++;
            }
            if ((shortcut & GAMEPAD_LEFT) != 0 && speed > 0) {
                speed--;
            }
            set_speed(speed);
        }
        if (menu_pressed && !frontend.menu.is_open()) {
            open_menu();
        }
        if (frontend.menu.is_open() && !run_menu()) {
            if ((ctl.flags & FLAG_QUIT_TO_HOME) == 0) {
                break;
            }
            frontend.show_home();
        }
        if (frontend.menu.is_open()) {
            frames_paused++;
            if (app.gamepad) {
                gamepad_update_timers();
            }
        } else {
            if (frontend.in_home) {
                run_home();
            } else {
                if (u32 now_ms = to_ms_since_boot(get_absolute_time()); frontend.menu.tick_draws(now_ms)) {
                    tick_toasts(now_ms);
                }
                run_frame();
            }
            frames_shown += app.skip_frame ? 0 : 1;

            u32 end = cycle_count();
            cycles = end - app.frame_start - app.stall_cycles;
            app.frame_start = end;
            app.stall_cycles = 0;
            total_cycles += cycles;
            min_cycles = cycles < min_cycles ? cycles : min_cycles;
            max_cycles = cycles > max_cycles ? cycles : max_cycles;
        }

        if (app.hash_output && (app.frame + 1) % OutputHash::CHECKPOINT_FRAMES == 0) {
            u32 checkpoint = (app.frame + 1) / OutputHash::CHECKPOINT_FRAMES - 1;
            if (checkpoint < CHECKPOINT_CAPACITY) {
                ctl.checkpoints[checkpoint][0] = app.hash.video;
                ctl.checkpoints[checkpoint][1] = app.hash.audio;
            }
        }
        ctl.frames_done = app.frame + 1;
    }
    if (app.gamepad) {
        gamepad_stop();
    }
    if (!frontend.in_home) {
        frontend.battery.save();
    }

    ctl.cycles_lo = (u32)total_cycles;
    ctl.cycles_hi = (u32)(total_cycles >> 32);
    ctl.min_frame_cycles = min_cycles;
    ctl.max_frame_cycles = max_cycles;
    ctl.frames_shown = app.live ? frames_shown : 0;
    ctl.uneven_frames = app.turns.uneven_frames;
    ctl.frames_paused = frames_paused;
    ctl.output_lines = app.live ? output_line_count() - start_lines : 0;
    ctl.late_lines = app.live ? output_late_lines() : 0;
    ctl.unfinished_lines = app.live ? output_unfinished_lines() : 0;
    ctl.audio_underruns = app.live ? audio_underruns() : 0;
    ctl.xip_accesses = xip_ctrl_hw->ctr_acc;
    ctl.xip_hits = xip_ctrl_hw->ctr_hit;
    ctl.video_hash = app.hash.video;
    ctl.audio_hash = app.hash.audio;

    // cold, as start_host_rom()
    auto save_final_state = [&]() MITE_COLD {
        HostStateWriter state;
        if (auto saved = emu_save_state(state); !saved) {
            fail("%s", saved.error());
        }
        state.flush();
        ctl.state_hash = state.hash;
        ctl.state_size = state.size;
    };
    if (!frontend.in_home) {
        save_final_state();
    }
}

extern "C" u8 __cold_bss_start__[], __cold_bss_end__[];
#if PICO_RP2040
extern "C" u8 __output_bss_start__[], __output_bss_end__[];
#endif

// Right after the SDK clock setup (PICO_RUNTIME_INIT_CLOCKS, "00500"), and so after its memset,
// before the static constructors. .cold_bss, and on the RP2040 .output_bss, lie outside the range the
// SDK zeroes, and flash_start() sets some of .cold_bss.
static void start_before_constructors()
{
    memset(__cold_bss_start__, 0, (size_t)(__cold_bss_end__ - __cold_bss_start__));
#if PICO_RP2040
    memset(__output_bss_start__, 0, (size_t)(__output_bss_end__ - __output_bss_start__));
#endif
    flash_start();
}
PICO_RUNTIME_INIT_FUNC(start_before_constructors, "00510");

} // namespace mite

int main()
{
    using namespace mite;

    board_start();
    stdio_init_all();
    cycle_counter_start();

    // the host only writes it once the magic is set
    auto& ctl = device_control;
    ctl.version = CONTROL_VERSION;
    ctl.status = STATUS_READY;
    ctl.magic = CONTROL_MAGIC;
    u32 start = watchdog_hw->scratch[0];
    watchdog_hw->scratch[0] = 0;
    frontend.standalone = start == STANDALONE_MAGIC;
    if (frontend.standalone) {
        // started by the loader at power-up, without the host: Home on the TV, until powered off, at the
        // card's resolution (run())
        ctl.frames = ~0u;
        ctl.flags = FLAG_LIVE | FLAG_GAMEPAD | FLAG_HOME | FLAG_QUIT_TO_HOME | FLAG_SD;
        ctl.speed = 1;
        ctl.capture_frame = NO_CAPTURE;
    } else {
        while (ctl.command != COMMAND_RUN) {
            tight_loop_contents();
        }
    }
    ctl.status = STATUS_RUNNING;
    run();
    MITE_LOGI("Done");
    stop(STATUS_DONE);
}
