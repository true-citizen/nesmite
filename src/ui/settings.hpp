#pragma once

#include <base/common.hpp>
#include <base/stream.hpp>
#include <emu/palette.hpp>
#include <string_view>

namespace mite {

enum ScalingMode : u8
{
    SCALING_PIXEL_PERFECT,
    SCALING_WIDE, // pixels 8/7 as wide as tall (the NES's pixel aspect ratio)
    SCALING_MODES,
};

// What Settings::crop_overscan blacks out: TVs cut off the top and bottom lines most (NESdev's
// action safe area, 256x224), and the sides less
enum CropMode : u8
{
    CROP_OFF,
    CROP_TOP_BOTTOM,
    CROP_ALL_SIDES,
    CROP_MODES,
};

// The border cropped on each side, in NES pixels
inline constexpr u32 OVERSCAN = 8;

// Dark output rows between NES lines, as a CRT's gaps between lines (on the board only): dimmed last,
// as the RP2040 lacks it
enum ScanlineMode : u8
{
    SCANLINES_OFF,
    SCANLINES_BLACK,
    SCANLINES_DIMMED,
    SCANLINE_MODES,
};

// The TV of the PC's largest pictures, showing the game as a NES over composite
// (src/platform/pc/sdl/crt_*)
enum CrtMode : u8
{
    CRT_CONSUMER,
    CRT_COMB,
    CRT_PVM,
    CRT_MODES,
};

// HDMI's resolution on the boards that offer 720p (MITE_FEATURE_HDMI_720P)
enum Resolution : u8
{
    RESOLUTION_480P, // 640x480
    RESOLUTION_720P, // 1280x720
    RESOLUTIONS,
};

// Where the sound plays: HDMI, an I2S DAC or a PWM filter
enum AudioOutput : u8
{
    AUDIO_OUTPUT_HDMI,
    AUDIO_OUTPUT_I2S,
    AUDIO_OUTPUT_PWM,
    AUDIO_OUTPUTS,
};

// A bit per audio output the build offers (none on the PC)
inline constexpr u32 AUDIO_OUTPUTS_OFFERED = MITE_FEATURE_AUDIO_HDMI << AUDIO_OUTPUT_HDMI | MITE_FEATURE_AUDIO_I2S << AUDIO_OUTPUT_I2S | MITE_FEATURE_AUDIO_PWM << AUDIO_OUTPUT_PWM;

inline constexpr u32 MAX_VOLUME = 100; // percent

// What the menus set, kept between runs
struct Settings final
{
    NesPaletteId palette;
    Resolution resolution;
    ScalingMode scaling;
    CropMode crop_overscan;
    ScanlineMode scanlines;
    bool sprite_limit; // 8 sprites per line, as the NES
    bool flip_ab; // the game sees A as B and B as A
    bool overclock_in_vblank; // after the vblank NMI rather than before it
    u16 overclock_lines; // see emu_set_extra_postrender_lines(), emu_set_extra_vblank_lines()
    AudioOutput audio_output; // always the first on the PC
    u8 volumes[AUDIO_OUTPUTS]; // percent, by audio output
    CrtMode crt;
    bool crt_red_push; // the colors of many US sets
    bool quick_menu_notice_seen; // Home's notice of the quick menu, shown before the first game

    bool operator==(const Settings&) const = default;

    u8 volume() const
    {
        return volumes[audio_output];
    }
};

inline constexpr Settings DEFAULT_SETTINGS = {
#if MITE_FEATURE_COMPOSITE_VIDEO
    .palette = PALETTE_NES_SIGNAL,
#else
    .palette = PALETTE_MESEN,
#endif
    .resolution = RESOLUTION_480P,
    .scaling = SCALING_PIXEL_PERFECT,
    .crop_overscan = CROP_OFF,
    .scanlines = SCANLINES_OFF,
    .sprite_limit = true,
    .flip_ab = false,
    .overclock_in_vblank = false,
    .overclock_lines = 0,
    // HDMI with HDMI video, else I2S if the board has it
    .audio_output = MITE_FEATURE_AUDIO_HDMI || !(MITE_FEATURE_AUDIO_I2S || MITE_FEATURE_AUDIO_PWM) ? AUDIO_OUTPUT_HDMI
        : MITE_FEATURE_AUDIO_I2S                                                                   ? AUDIO_OUTPUT_I2S
                                                                                                   : AUDIO_OUTPUT_PWM,
    // lower for I2S and PWM, which often drive headphones, except for pico-bootLoader: its other
    // programs are louder
    .volumes = {MAX_VOLUME, MITE_FEATURE_PICO_BOOTLOADER ? 75 : 50, MITE_FEATURE_PICO_BOOTLOADER ? MAX_VOLUME : 50},
    .crt = CRT_CONSUMER,
    .crt_red_push = true,
    .quick_menu_notice_seen = false,
};

// The highest overclock
inline constexpr u16 MAX_OVERCLOCK_LINES = 262;

// The settings, in the order of the menus and of the file. Each picture's two settings come first, its
// colors then (after the resolution) its shape, each next to the other picture's (see
// focusable_setting()).
enum SettingId : u8
{
    SETTING_PALETTE,
    SETTING_CRT_COLORS,
    SETTING_RESOLUTION,
    SETTING_SCALING,
    SETTING_CRT,
    SETTING_CROP,
    SETTING_SCANLINES,
    SETTING_AUDIO_OUTPUT,
    SETTING_VOLUME_HDMI, // one per audio output, the menus showing that of the selected one
    SETTING_VOLUME_I2S,
    SETTING_VOLUME_PWM,
    SETTING_FLIP_AB,
    SETTING_BT_PAIRING, // an action: pairs a Bluetooth gamepad (MITE_FEATURE_BLUETOOTH)
    SETTING_SPRITE_LIMIT,
    SETTING_OVERCLOCK_LINES,
    SETTING_OVERCLOCK_IN_VBLANK,
    SETTING_QUICK_MENU_NOTICE_SEEN,
    SETTING_COUNT,
};

// A setting: its field, its line in the file, and how the menus show it. A number has no value names,
// and else a value is an index in them.
struct SettingEntry final
{
    const char* key; // the field name, or null if this build leaves it out of the file
    u8 offset;
    u8 size;
    bool home_only; // not in the quick menu
    bool previewable; // the quick menu's tip offers a look at the game
    bool action; // A opens it: no field, no value
    const char* label; // none for a setting the menus don't show
    u16 max_value;
    const char* const* value_names; // in the file
    const char* const* value_labels; // in the menus
    const char* heading; // of the group it starts in Home, if any
    const char* const* tip;
    u8 tip_lines; // up to MAX_TIP_LINES
};

inline constexpr u32 MAX_TIP_LINES = 2;

extern const SettingEntry SETTING_ENTRIES[SETTING_COUNT];

inline constexpr bool is_volume_setting(u32 id)
{
    return id - SETTING_VOLUME_HDMI < AUDIO_OUTPUTS;
}

// A setting's number, or the index of its value
u32 setting_value(const Settings& settings, u32 id);

// Whether the build offers a choice's value (the audio outputs vary)
bool setting_value_offered(u32 id, u32 value);

void set_setting_value(Settings& settings, u32 id, u32 value);

// Sets the emulator's palette, sprite limit and overclock.
void apply_settings(const Settings& settings);

// A volume's gain, times 65536: squared, as loudness follows the logarithm of the amplitude
u32 volume_gain(u32 percent);

// The settings file: a "key = value" line per setting, named as the fields and their values (e.g.
// "palette = fbx_smooth", "sprite_limit = true", "volume_i2s = 20"), in SettingId's order.

// Writes the settings' text, a line at a time (so that the board needs no buffer for it all).
void settings_to_text(const Settings& settings, Writer& out);

// A line's room, with its newline (and a terminator): every line written fits, so a parser may skip
// longer ones unseen.
inline constexpr u32 SETTINGS_LINE_CAPACITY = 128;

// Parses the settings' text a line at a time (so that the board needs no buffer for it all), over the
// defaults: unknown keys and invalid values are skipped (and logged), and a key given twice takes the
// last value.
class SettingsParser final
{
public:
    // A line, without its newline
    void parse_line(std::string_view line);

    const Settings& settings() const
    {
        return settings_;
    }

private:
    Settings settings_ = DEFAULT_SETTINGS;
};

} // namespace mite
