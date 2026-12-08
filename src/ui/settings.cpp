#include <ui/settings.hpp>
#include <base/log.hpp>
#include <base/min_max.hpp>
#include <emu/emu.hpp>
#include <ui/overlay.hpp>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>

namespace mite {

// The values' names in the file, and in the menus, by value: those a build may lack come last
static constexpr const char* BOOL_NAMES[] = {"false", "true"};
static constexpr const char* OFF_ON_LABELS[] = {"OFF", "ON"};
static constexpr const char* PALETTE_NAMES[] = {"fbx_smooth", "fbx_nes_classic", "fbx_composite_direct", "fbx_pvm_style_d93", "mesen", "sony_cxa", "nes_signal"};
static constexpr const char* PALETTE_LABELS[] = {"FBX SMOOTH", "FBX NES CLASSIC", "FBX COMP. DIRECT", "FBX PVM STYLE D93", "MESEN", "SONY CXA", "NES SIGNAL"};
static_assert(std::size(PALETTE_NAMES) == NES_PALETTES && std::size(PALETTE_LABELS) == NES_PALETTES);
// NES Signal, the PPU's own signal, only where it's the signal sent
#if MITE_FEATURE_COMPOSITE_VIDEO
static constexpr u32 PALETTES_OFFERED = NES_PALETTES;
#else
static constexpr u32 PALETTES_OFFERED = PALETTE_NES_SIGNAL;
#endif
static constexpr const char* RESOLUTION_NAMES[] = {"640x480", "1280x720"};
static constexpr const char* RESOLUTION_LABELS[] = {"640X480", "1280X720"};
static_assert(std::size(RESOLUTION_NAMES) == RESOLUTIONS && std::size(RESOLUTION_LABELS) == RESOLUTIONS);
static constexpr const char* SCALING_NAMES[] = {"pixel_perfect", "wide"};
static constexpr const char* SCALING_LABELS[] = {"PIXEL PERFECT", "WIDE"};
static_assert(std::size(SCALING_NAMES) == SCALING_MODES && std::size(SCALING_LABELS) == SCALING_MODES);
static constexpr const char* CRT_NAMES[] = {"consumer", "comb", "pvm"};
static constexpr const char* CRT_LABELS[] = {"CONSUMER TV", "COMB FILTER TV", "PVM STYLE"};
static_assert(std::size(CRT_NAMES) == CRT_MODES && std::size(CRT_LABELS) == CRT_MODES);
static constexpr const char* CRT_COLORS_LABELS[] = {"STANDARD", "RED PUSH"};
static constexpr const char* CROP_NAMES[] = {"off", "top_bottom", "all_sides"};
static constexpr const char* CROP_LABELS[] = {"OFF", "TOP AND BOTTOM", "ALL SIDES"};
static_assert(std::size(CROP_NAMES) == CROP_MODES && std::size(CROP_LABELS) == CROP_MODES);
static constexpr const char* SCANLINES_NAMES[] = {"off", "black", "dimmed"};
static_assert(std::size(SCANLINES_NAMES) == SCANLINE_MODES);
#if MITE_FEATURE_DIMMED_SCANLINES
static constexpr const char* SCANLINES_LABELS[] = {"OFF", "BLACK", "DIMMED"};
#else
static constexpr const char* SCANLINES_LABELS[] = {"OFF", "ON"};
#endif
static constexpr const char* AUDIO_OUTPUT_NAMES[] = {"hdmi", "i2s", "pwm"};
static constexpr const char* AUDIO_OUTPUT_LABELS[] = {"HDMI", "I2S", "PWM"};
static_assert(std::size(AUDIO_OUTPUT_NAMES) == AUDIO_OUTPUTS && std::size(AUDIO_OUTPUT_LABELS) == AUDIO_OUTPUTS);
static constexpr const char* SPRITE_LIMIT_LABELS[] = {"FLICKER-FREE", "CLASSIC"};
static constexpr const char* TIMING_LABELS[] = {"BEFORE VBLANK", "AFTER VBLANK"};

static constexpr const char* RESOLUTION_TIP[] = {"720P IS SHARPER, HAS LESS LAG ON SOME", "TVS, BUT IS MORE PRONE TO NOISE."};
static constexpr const char* SCALING_TIP[] = {"KEEP PIXEL PERFECT FOR BEST RESULTS", "WITH AN EXTERNAL SCALER."};
static constexpr const char* CRT_TIP[] = {"A NES ON A CRT, OVER COMPOSITE."};
static constexpr const char* CRT_COLORS_TIP[] = {"RED PUSH: THE WARMER COLORS OF MANY", "US SETS."};
static constexpr const char* CROP_TIP[] = {"HIDES THE BORDERS TVS CUT OFF."};
static constexpr const char* SCANLINES_TIP[] = {"POOR MAN'S CRT"};
static constexpr const char* SPRITE_LIMIT_TIP[] = {"PREVENTS THE SPRITE FLICKERING", "SEEN ON ORIGINAL HARDWARE."};
static constexpr const char* OVERCLOCK_LINES_TIP[] = {"PREVENTS SLOWDOWN IN GAMES THAT COULD", "NOT KEEP UP ON ORIGINAL HARDWARE."};
static constexpr const char* OVERCLOCK_IN_VBLANK_TIP[] = {"WHEN THE EXTRA LINES RUN.", "IF A GAME BREAKS, TRY THE OTHER ONE."};
static constexpr const char* AUDIO_OUTPUT_TIP[] = {"WHERE THE SOUND PLAYS."};
static constexpr const char* VOLUME_TIP[] = {"AUDIO OUTPUT LEVEL"};
static constexpr const char* FLIP_AB_TIP[] = {"FLIPS BUTTONS."};
static constexpr const char* BT_PAIRING_TIP[] = {"PAIRS A BLUETOOTH GAMEPAD."};

#define MITE_FIELD(field)                    .key = #field, .offset = offsetof(Settings, field), .size = sizeof(Settings::field)
#define MITE_CHOICE(file_names, menu_labels) .max_value = std::size(menu_labels) - 1, .value_names = file_names, .value_labels = menu_labels
#define MITE_TIP(lines)                      .tip = lines, .tip_lines = std::size(lines)
// The PC, which has none of these audio outputs, keeps one volume under the old key
#define MITE_BOARD_KEY(name) .key = AUDIO_OUTPUTS_OFFERED != 0 ? name : nullptr
#define MITE_VOLUME(output)  .offset = offsetof(Settings, volumes) + output, .size = 1, .label = "VOLUME", .max_value = MAX_VOLUME, MITE_TIP(VOLUME_TIP)
constexpr SettingEntry SETTING_ENTRIES[SETTING_COUNT] MITE_COLD_RODATA = {
    {MITE_FIELD(palette), .previewable = true, .label = "COLOR PALETTE", .max_value = PALETTES_OFFERED - 1, .value_names = PALETTE_NAMES, .value_labels = PALETTE_LABELS},
    {MITE_FIELD(crt_red_push), .previewable = true, .label = "CRT COLORS", MITE_CHOICE(BOOL_NAMES, CRT_COLORS_LABELS), MITE_TIP(CRT_COLORS_TIP)},
    {MITE_FIELD(resolution), .home_only = true, .label = "RESOLUTION", MITE_CHOICE(RESOLUTION_NAMES, RESOLUTION_LABELS), MITE_TIP(RESOLUTION_TIP)},
    {MITE_FIELD(scaling), .previewable = true, .label = "SCALING MODE", MITE_CHOICE(SCALING_NAMES, SCALING_LABELS), MITE_TIP(SCALING_TIP)},
    {MITE_FIELD(crt), .previewable = true, .label = "CRT TYPE", MITE_CHOICE(CRT_NAMES, CRT_LABELS), MITE_TIP(CRT_TIP)},
    {MITE_FIELD(crop_overscan), .previewable = true, .label = "CROP OVERSCAN", MITE_CHOICE(CROP_NAMES, CROP_LABELS), MITE_TIP(CROP_TIP)},
    {MITE_FIELD(scanlines), .previewable = true, .label = "SCANLINES", MITE_CHOICE(SCANLINES_NAMES, SCANLINES_LABELS), MITE_TIP(SCANLINES_TIP)},
    {MITE_BOARD_KEY("audio_output"), .offset = offsetof(Settings, audio_output), .size = 1, .label = "AUDIO OUT", MITE_CHOICE(AUDIO_OUTPUT_NAMES, AUDIO_OUTPUT_LABELS), MITE_TIP(AUDIO_OUTPUT_TIP)},
    {.key = AUDIO_OUTPUTS_OFFERED != 0 ? "volume_hdmi" : "volume", MITE_VOLUME(AUDIO_OUTPUT_HDMI)},
    {MITE_BOARD_KEY("volume_i2s"), MITE_VOLUME(AUDIO_OUTPUT_I2S)},
    {MITE_BOARD_KEY("volume_pwm"), MITE_VOLUME(AUDIO_OUTPUT_PWM)},
    {MITE_FIELD(flip_ab), .label = "FLIP " TEXT_ICON_A " " TEXT_ICON_B, MITE_CHOICE(BOOL_NAMES, OFF_ON_LABELS), .heading = "CONTROLS", MITE_TIP(FLIP_AB_TIP)},
    {.home_only = true, .action = true, .label = "BT PAIRING", MITE_TIP(BT_PAIRING_TIP)},
    {MITE_FIELD(sprite_limit), .home_only = true, .label = "SPRITE LIMIT", MITE_CHOICE(BOOL_NAMES, SPRITE_LIMIT_LABELS), .heading = "EMULATION", MITE_TIP(SPRITE_LIMIT_TIP)},
    {MITE_FIELD(overclock_lines), .home_only = true, .label = "OVERCLOCK LINES", .max_value = MAX_OVERCLOCK_LINES, MITE_TIP(OVERCLOCK_LINES_TIP)},
    {MITE_FIELD(overclock_in_vblank), .home_only = true, .label = "OVERCLOCK TIMING", MITE_CHOICE(BOOL_NAMES, TIMING_LABELS), MITE_TIP(OVERCLOCK_IN_VBLANK_TIP)},
    {MITE_FIELD(quick_menu_notice_seen), .max_value = 1, .value_names = BOOL_NAMES},
};
#undef MITE_FIELD
#undef MITE_CHOICE
#undef MITE_TIP
#undef MITE_BOARD_KEY
#undef MITE_VOLUME

static_assert([] {
    auto length = [](const char* text) {
        return (u32)std::char_traits<char>::length(text);
    };
    for (const SettingEntry& setting : SETTING_ENTRIES) {
        if (setting.key == nullptr) {
            continue;
        }
        // the values fit the field, a number has no names, a choice shown has labels, and the tip fits
        bool labeled = setting.value_labels != nullptr || setting.label == nullptr;
        if (setting.max_value >= 1u << 8 * setting.size || (setting.value_names == nullptr ? setting.value_labels != nullptr : !labeled) || setting.tip_lines > MAX_TIP_LINES) {
            return false;
        }
        // the lines written fit in what's read, with snprintf's terminator
        u32 value_length = 0;
        if (setting.value_names != nullptr) {
            for (u32 i = 0; i <= setting.max_value; i++) {
                value_length = max(value_length, length(setting.value_names[i]));
            }
        } else {
            for (u32 rest = setting.max_value; rest != 0 || value_length == 0; rest /= 10) {
                value_length++;
            }
        }
        if (length(setting.key) + 3 + value_length + 1 >= SETTINGS_LINE_CAPACITY) {
            return false;
        }
    }
    return true;
}());

MITE_COLD u32 setting_value(const Settings& settings, u32 id)
{
    const SettingEntry& setting = SETTING_ENTRIES[id];
    u16 value = 0;
    memcpy(&value, reinterpret_cast<const byte*>(&settings) + setting.offset, setting.size);
    return value;
}

MITE_COLD bool setting_value_offered(u32 id, u32 value)
{
    return id != SETTING_AUDIO_OUTPUT || (AUDIO_OUTPUTS_OFFERED >> value & 1) != 0;
}

MITE_COLD void set_setting_value(Settings& settings, u32 id, u32 value)
{
    const SettingEntry& setting = SETTING_ENTRIES[id];
    u16 field = (u16)value;
    memcpy(reinterpret_cast<byte*>(&settings) + setting.offset, &field, setting.size);
}

MITE_COLD void apply_settings(const Settings& settings)
{
    select_nes_palette(settings.palette);
    emu_set_limit_sprites(settings.sprite_limit);
    emu_set_extra_postrender_lines(settings.overclock_in_vblank ? 0 : settings.overclock_lines);
    emu_set_extra_vblank_lines(settings.overclock_in_vblank ? settings.overclock_lines : 0);
}

MITE_COLD u32 volume_gain(u32 percent)
{
    return percent * percent * 65536 / (MAX_VOLUME * MAX_VOLUME);
}

MITE_COLD void settings_to_text(const Settings& settings, Writer& out)
{
    char line[SETTINGS_LINE_CAPACITY];
    for (u32 id = 0; id < SETTING_COUNT; id++) {
        const SettingEntry& setting = SETTING_ENTRIES[id];
        if (setting.key == nullptr) {
            continue;
        }
        u32 value = setting_value(settings, id);
        u32 size;
        if (setting.value_names != nullptr) {
            size = (u32)snprintf(line, sizeof(line), "%s = %s\n", setting.key, setting.value_names[value]);
        } else {
            size = (u32)snprintf(line, sizeof(line), "%s = %u\n", setting.key, (uint)value);
        }
        out.write(byte_span(line, size));
    }
}

MITE_COLD void SettingsParser::parse_line(std::string_view line)
{
    auto trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
            s.remove_prefix(1);
        }
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
            s.remove_suffix(1);
        }
        return s;
    };
    auto parse = [](u32 id, std::string_view value) -> std::optional<u16> {
        const SettingEntry& setting = SETTING_ENTRIES[id];
        if (setting.value_names != nullptr) {
            for (u32 i = 0; i <= setting.max_value; i++) {
                if (value == setting.value_names[i] && setting_value_offered(id, i)) {
                    return (u16)i;
                }
            }
            return std::nullopt;
        }
        u32 number = 0;
        for (char c : value) {
            if (c < '0' || c > '9' || (number = number * 10 + (u32)(c - '0')) > setting.max_value) {
                return std::nullopt;
            }
        }
        return value.empty() ? std::nullopt : std::optional((u16)number);
    };

    if (trim(line).empty()) {
        return;
    }
    // without substr(), which can throw
    size_t equals = min(line.find('='), line.size());
    std::string_view key = trim({line.data(), equals});
    std::string_view value = equals < line.size() ? trim({line.data() + equals + 1, line.size() - equals - 1}) : std::string_view();
    for (u32 id = 0; id < SETTING_COUNT; id++) {
        if (SETTING_ENTRIES[id].key != nullptr && key == SETTING_ENTRIES[id].key) {
            if (auto parsed = parse(id, value)) {
                set_setting_value(settings_, id, *parsed);
                return;
            }
            break;
        }
    }
    MITE_LOGW("Ignoring the setting \"%.*s\"", (int)line.size(), line.data());
}

} // namespace mite
